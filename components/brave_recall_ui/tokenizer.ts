// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

// Pure-TypeScript Gemma 3 / EmbeddingGemma BPE tokenizer parsed from
// Hugging Face `tokenizer.json`. Uses the exact space -> "▁", byte-fallback,
// lowest-rank leftmost-tie BPE merge order, and <bos> ... <eos> framing as
// Recall's GemmaTokenizer.kt.

const EMPTY = -1
const SPACE_MARKER = '\u2581' // '▁'

interface Candidate {
  rank: number
  left: number
  leftId: number
  rightId: number
  mergedId: number
}

class MergeTable {
  private readonly lefts: Int32Array
  private readonly rights: Int32Array
  private readonly ranks: Int32Array
  private readonly mergedIds: Int32Array
  private readonly mask: number

  constructor(expectedEntries: number) {
    let cap = 16
    while (cap < expectedEntries * 2) {
      cap <<= 1
    }
    this.mask = cap - 1
    this.lefts = new Int32Array(cap).fill(EMPTY)
    this.rights = new Int32Array(cap)
    this.ranks = new Int32Array(cap)
    this.mergedIds = new Int32Array(cap)
  }

  private hashSlot(left: number, right: number): number {
    // Mix two 20-bit token IDs with Knuth multiplicative hashing.
    let h = Math.imul(left ^ Math.imul(right, 0x9e3779b1), 0x85ebca6b)
    h ^= h >>> 13
    return h & this.mask
  }

  put(left: number, right: number, rank: number, merged: number) {
    let slot = this.hashSlot(left, right)
    while (this.lefts[slot] !== EMPTY) {
      if (this.lefts[slot] === left && this.rights[slot] === right) {
        return
      }
      slot = (slot + 1) & this.mask
    }
    this.lefts[slot] = left
    this.rights[slot] = right
    this.ranks[slot] = rank
    this.mergedIds[slot] = merged
  }

  find(left: number, right: number): number {
    let slot = this.hashSlot(left, right)
    while (true) {
      const k = this.lefts[slot]
      if (k === left && this.rights[slot] === right) {
        return slot
      }
      if (k === EMPTY) {
        return -1
      }
      slot = (slot + 1) & this.mask
    }
  }

  rank(slot: number): number {
    return this.ranks[slot]
  }

  merged(slot: number): number {
    return this.mergedIds[slot]
  }
}

class MinHeap {
  private readonly items: Candidate[] = []

  get size(): number {
    return this.items.length
  }

  push(item: Candidate) {
    const items = this.items
    let i = items.length
    items.push(item)
    while (i > 0) {
      const p = (i - 1) >> 1
      if (compareCandidate(items[i], items[p]) >= 0) {
        break
      }
      const tmp = items[i]
      items[i] = items[p]
      items[p] = tmp
      i = p
    }
  }

  pop(): Candidate | undefined {
    const items = this.items
    if (items.length === 0) {
      return undefined
    }
    const top = items[0]
    const last = items.pop()!
    if (items.length > 0) {
      items[0] = last
      let i = 0
      const len = items.length
      while (true) {
        const l = (i << 1) + 1
        const r = l + 1
        let best = i
        if (l < len && compareCandidate(items[l], items[best]) < 0) {
          best = l
        }
        if (r < len && compareCandidate(items[r], items[best]) < 0) {
          best = r
        }
        if (best === i) {
          break
        }
        const tmp = items[i]
        items[i] = items[best]
        items[best] = tmp
        i = best
      }
    }
    return top
  }
}

function compareCandidate(a: Candidate, b: Candidate): number {
  return a.rank !== b.rank ? a.rank - b.rank : a.left - b.left
}

interface TokenizerJson {
  model?: {
    vocab?: Record<string, number>
    merges?: Array<string | [string, string]>
  }
  added_tokens?: Array<{ id?: number; content?: string }>
}

export class GemmaTokenizer {
  private readonly charIds: Map<string, number>
  private readonly byteIds: Int32Array
  private readonly merges: MergeTable
  private readonly bosId: number
  private readonly eosId: number
  private readonly unkId: number
  private readonly utf8 = new TextEncoder()

  private constructor(
    charIds: Map<string, number>,
    byteIds: Int32Array,
    merges: MergeTable,
    bosId: number,
    eosId: number,
    unkId: number,
  ) {
    this.charIds = charIds
    this.byteIds = byteIds
    this.merges = merges
    this.bosId = bosId
    this.eosId = eosId
    this.unkId = unkId
  }

  static fromJson(raw: TokenizerJson): GemmaTokenizer {
    const vocab = raw.model?.vocab
    const mergesList = raw.model?.merges
    if (!vocab || !mergesList) {
      throw new Error('tokenizer.json missing model vocab or merges')
    }

    const special = new Map<string, number>()
    if (Array.isArray(raw.added_tokens)) {
      for (const entry of raw.added_tokens) {
        if (typeof entry.content === 'string' && typeof entry.id === 'number') {
          special.set(entry.content, entry.id)
        }
      }
    }

    const charIds = new Map<string, number>()
    for (const token of Object.keys(vocab)) {
      if (Array.from(token).length === 1) {
        charIds.set(token, vocab[token])
      }
    }

    const byteIds = new Int32Array(256)
    for (let b = 0; b < 256; b++) {
      const hex = b.toString(16).toUpperCase().padStart(2, '0')
      const key = `<0x${hex}>`
      byteIds[b] = Object.hasOwn(vocab, key) ? vocab[key] : -1
    }

    const table = new MergeTable(mergesList.length)
    for (let rank = 0; rank < mergesList.length; rank++) {
      const pair = mergesList[rank]
      let a: string
      let b: string
      if (typeof pair === 'string') {
        const cut = pair.indexOf(' ')
        if (cut < 0) {
          continue
        }
        a = pair.slice(0, cut)
        b = pair.slice(cut + 1)
      } else if (Array.isArray(pair) && pair.length >= 2) {
        a = pair[0]
        b = pair[1]
      } else {
        continue
      }
      const left = vocab[a]
      const right = vocab[b]
      const merged = vocab[a + b]
      if (left !== undefined && right !== undefined && merged !== undefined) {
        table.put(left, right, rank, merged)
      }
    }

    const bosId = special.get('<bos>') ?? vocab['<bos>']
    const eosId = special.get('<eos>') ?? vocab['<eos>']
    const unkId = special.get('<unk>') ?? vocab['<unk>'] ?? 0
    if (bosId === undefined || eosId === undefined) {
      throw new Error('tokenizer.json missing <bos> or <eos>')
    }
    return new GemmaTokenizer(charIds, byteIds, table, bosId, eosId, unkId)
  }

  encode(text: string, maxTokens = 512): number[] {
    const replaced = text.replace(/ /g, SPACE_MARKER)
    const body = this.bpe(this.initialSymbols(replaced))
    const room = Math.max(0, maxTokens - 2)
    const kept = body.length > room ? body.subarray(0, room) : body
    const out = new Array<number>(kept.length + 2)
    out[0] = this.bosId
    for (let i = 0; i < kept.length; i++) {
      out[i + 1] = kept[i]
    }
    out[out.length - 1] = this.eosId
    return out
  }

  private initialSymbols(text: string): Int32Array {
    const ids: number[] = []
    for (const ch of text) {
      const id = this.charIds.get(ch)
      if (id !== undefined) {
        ids.push(id)
      } else {
        for (const byte of this.utf8.encode(ch)) {
          const byteId = this.byteIds[byte]
          ids.push(byteId >= 0 ? byteId : this.unkId)
        }
      }
    }
    return Int32Array.from(ids)
  }

  private bpe(symbols: Int32Array): Int32Array {
    const n = symbols.length
    if (n < 2) {
      return symbols
    }
    const ids = new Int32Array(symbols)
    const prev = new Int32Array(n)
    const next = new Int32Array(n)
    const alive = new Uint8Array(n).fill(1)
    for (let i = 0; i < n; i++) {
      prev[i] = i - 1
      next[i] = i + 1 < n ? i + 1 : -1
    }

    const queue = new MinHeap()
    const offer = (left: number) => {
      const right = next[left]
      if (right < 0) {
        return
      }
      const slot = this.merges.find(ids[left], ids[right])
      if (slot >= 0) {
        queue.push({
          rank: this.merges.rank(slot),
          left,
          leftId: ids[left],
          rightId: ids[right],
          mergedId: this.merges.merged(slot),
        })
      }
    }

    for (let i = 0; i < n - 1; i++) {
      offer(i)
    }

    while (queue.size > 0) {
      const c = queue.pop()!
      const right = next[c.left]
      if (
        !alive[c.left] ||
        right < 0 ||
        ids[c.left] !== c.leftId ||
        ids[right] !== c.rightId
      ) {
        continue
      }
      ids[c.left] = c.mergedId
      alive[right] = 0
      const after = next[right]
      next[c.left] = after
      if (after >= 0) {
        prev[after] = c.left
      }
      if (prev[c.left] >= 0) {
        offer(prev[c.left])
      }
      offer(c.left)
    }

    const out: number[] = []
    let i = 0
    while (i >= 0) {
      out.push(ids[i])
      i = next[i]
    }
    return Int32Array.from(out)
  }
}
