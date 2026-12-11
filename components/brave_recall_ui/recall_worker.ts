// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

import { encodeVector, prepareVector } from './codec'
import {
  ensureOrt,
  installTrustedTypesPolicy,
  type Ort,
  type OrtSession,
  type OrtSessionOptions,
} from './ort_env'
import { GemmaTokenizer } from './tokenizer'

installTrustedTypesPolicy()

const MODEL_URL = '/model/model_quantized.onnx'
const MODEL_DATA_URL = '/model/model_quantized.onnx_data'
const TOKENIZER_URL = '/model/tokenizer.json'
const MAX_TOKENS = 512
const IDLE_UNLOAD_MS = 30_000

type WorkerRequest =
  | { id: number; type: 'verify' }
  | { id: number; type: 'release' }
  | { id: number; type: 'embedQuery'; query: string }
  | {
      id: number
      type: 'embedDocs'
      items: Array<{ title: string | null; text: string }>
    }

let ortRef: Ort | null = null
let session: OrtSession | null = null
let tokenizer: GemmaTokenizer | null = null
let unloadTimer: ReturnType<typeof setTimeout> | null = null
let queue: Promise<unknown> = Promise.resolve()

function serialized<T>(fn: () => Promise<T>): Promise<T> {
  const result = queue.then(fn)
  queue = result.catch(() => {})
  return result
}

function resetUnloadTimer() {
  if (unloadTimer !== null) {
    clearTimeout(unloadTimer)
  }
  unloadTimer = setTimeout(() => {
    unloadTimer = null
    void releaseModel()
  }, IDLE_UNLOAD_MS)
}

async function releaseModel() {
  if (unloadTimer !== null) {
    clearTimeout(unloadTimer)
    unloadTimer = null
  }
  const s = session
  session = null
  tokenizer = null
  if (s) {
    try {
      await s.release()
    } catch {
      // Ignore cleanup errors.
    }
  }
}

async function fetchBytes(url: string): Promise<Uint8Array> {
  const res = await fetch(url)
  if (!res.ok) {
    throw new Error(`HTTP ${res.status} fetching ${url}`)
  }
  return new Uint8Array(await res.arrayBuffer())
}

async function loadModel(): Promise<{
  ort: Ort
  session: OrtSession
  tokenizer: GemmaTokenizer
}> {
  if (ortRef && session && tokenizer) {
    return { ort: ortRef, session, tokenizer }
  }
  const [ort, modelBytes, modelDataBytes, tokJson] = await Promise.all([
    ensureOrt(),
    fetchBytes(MODEL_URL),
    fetchBytes(MODEL_DATA_URL),
    fetch(TOKENIZER_URL).then((r) => {
      if (!r.ok) {
        throw new Error(`HTTP ${r.status} fetching ${TOKENIZER_URL}`)
      }
      return r.json()
    }),
  ])

  const parsedTokenizer = GemmaTokenizer.fromJson(tokJson)
  const options: OrtSessionOptions = {
    executionProviders: ['wasm'],
    extra: {
      session: {
        disable_prepacking: '1',
      },
    },
    externalData: [{ path: 'model_quantized.onnx_data', data: modelDataBytes }],
  }
  const created = await ort.InferenceSession.create(modelBytes, options)
  ortRef = ort
  session = created
  tokenizer = parsedTokenizer
  return { ort, session: created, tokenizer: parsedTokenizer }
}

async function embedOne(prompt: string): Promise<Float32Array> {
  const { ort, session: activeSession, tokenizer: activeTokenizer } =
    await loadModel()
  const tokenIds = activeTokenizer.encode(prompt, MAX_TOKENS)
  const len = tokenIds.length
  const inputData = new BigInt64Array(len)
  const maskData = new BigInt64Array(len)
  const one = BigInt(1)
  for (let i = 0; i < len; i++) {
    inputData[i] = BigInt(tokenIds[i])
    maskData[i] = one
  }
  const inputTensor = new ort.Tensor('int64', inputData, [1, len])
  const maskTensor = new ort.Tensor('int64', maskData, [1, len])
  let outputTensor: import('onnxruntime-web').Tensor | undefined
  try {
    const outputs = await activeSession.run(
      {
        input_ids: inputTensor,
        attention_mask: maskTensor,
      },
      ['sentence_embedding'],
    )
    outputTensor = outputs.sentence_embedding
    if (!outputTensor) {
      throw new Error('Model returned no sentence_embedding output')
    }
    const raw = outputTensor.data as Float32Array
    const vec = prepareVector(raw)
    for (let i = 0; i < vec.length; i++) {
      if (Number.isNaN(vec[i])) {
        throw new Error('Model produced NaN embedding')
      }
    }
    return vec
  } finally {
    inputTensor.dispose()
    maskTensor.dispose()
    outputTensor?.dispose()
    resetUnloadTimer()
  }
}

const workerScope = self as unknown as {
  postMessage: (message: unknown, transfer?: Transferable[]) => void
}

self.onmessage = async (event: MessageEvent<WorkerRequest>) => {
  const msg = event.data
  try {
    if (msg.type === 'release') {
      await serialized(() => releaseModel())
      workerScope.postMessage({ id: msg.id, ok: true, result: null })
      return
    }
    if (msg.type === 'verify') {
      const vec = await serialized(() =>
        embedOne('task: search result | query: test'),
      )
      workerScope.postMessage({ id: msg.id, ok: true, result: { dims: vec.length } })
      return
    }
    if (msg.type === 'embedQuery') {
      const vec = await serialized(() =>
        embedOne(`task: search result | query: ${msg.query}`),
      )
      workerScope.postMessage(
        { id: msg.id, ok: true, result: vec },
        [vec.buffer as ArrayBuffer],
      )
      return
    }
    if (msg.type === 'embedDocs') {
      const vectors = await serialized(async () => {
        const out: Uint8Array[] = []
        for (const item of msg.items) {
          const title = item.title && item.title.trim() ? item.title.trim() : 'none'
          const vec = await embedOne(`title: ${title} | text: ${item.text}`)
          out.push(encodeVector(vec))
        }
        return out
      })
      const transfer: Transferable[] = vectors.map(
        (v) => v.buffer as ArrayBuffer,
      )
      workerScope.postMessage({ id: msg.id, ok: true, result: vectors }, transfer)
    }
  } catch (error) {
    workerScope.postMessage({
      id: msg.id,
      ok: false,
      error: error instanceof Error ? error.message : String(error),
    })
  }
}
