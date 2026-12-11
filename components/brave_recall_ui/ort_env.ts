// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

import * as ort from 'onnxruntime-web/wasm'
import wasmUrl from 'onnxruntime-web/ort-wasm-simd-threaded.wasm'

export type Ort = typeof import('onnxruntime-web')
export type OrtTensor = import('onnxruntime-web').Tensor
export type OrtSession = import('onnxruntime-web').InferenceSession
export type OrtSessionOptions =
  import('onnxruntime-web').InferenceSession.SessionOptions

let ortConfigured = false

export function installTrustedTypesPolicy() {
  const tt = (
    globalThis as unknown as {
      trustedTypes?: {
        defaultPolicy?: unknown
        createPolicy: (
          name: string,
          rules: { createScriptURL?: (url: string) => string },
        ) => unknown
      }
    }
  ).trustedTypes
  if (!tt || tt.defaultPolicy) {
    return
  }
  try {
    tt.createPolicy('default', {
      createScriptURL: (url: string) => {
        const u = new URL(url, location.href)
        if (u.origin !== location.origin) {
          throw new TypeError('Trusted Types: blocked cross-origin script ' + url)
        }
        const p = u.pathname
        if (
          p === '/recall_worker.bundle.js' ||
          (p.startsWith('/ort.wasm.bundle.min.') && p.endsWith('.js')) ||
          (p.startsWith('/ort-wasm-simd-threaded.') && p.endsWith('.js'))
        ) {
          return url
        }
        throw new TypeError('Trusted Types: blocked script URL ' + url)
      },
    })
  } catch {
    // Ignore if default policy was already installed earlier.
  }
}

export async function ensureOrt(): Promise<Ort> {
  if (!ortConfigured) {
    ort.env.wasm.numThreads = globalThis.crossOriginIsolated
      ? Math.min(4, globalThis.navigator.hardwareConcurrency || 2)
      : 1
    ort.env.wasm.simd = true
    ort.env.wasm.wasmPaths = { wasm: wasmUrl }
    ortConfigured = true
  }
  return ort
}
