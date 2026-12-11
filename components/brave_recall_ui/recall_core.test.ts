// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

import { describe, expect, it } from '@jest/globals'

import { chunkPage, isDense } from './chunker'
import { BYTES, DIMENSIONS, dotEncoded, encodeVector, prepareVector } from './codec'
import { GemmaTokenizer } from './tokenizer'

describe('Brave Recall core', () => {
  it('removes navigation blocks and merges split paragraphs', () => {
    const raw = [
      'Home',
      'Notizie',
      'Sport',
      'Cultura',
      'Contatti',
      'Accedi',
      'Questo è un articolo abbastanza lungo che',
      'continua nella riga successiva senza interruzione.',
    ].join('\n')
    const chunks = chunkPage(raw)
    expect(chunks).toHaveLength(1)
    expect(chunks[0]).toBe(
      'Questo è un articolo abbastanza lungo che continua nella riga successiva senza interruzione.',
    )
  })

  it('detects CJK-dense text and chunks with smaller bounds', () => {
    const cjk = '今天天气真不错。'.repeat(80)
    expect(isDense([cjk])).toBe(true)
    const chunks = chunkPage(cjk)
    expect(chunks.length).toBeGreaterThan(1)
    for (const c of chunks) {
      expect(c.length).toBeLessThanOrEqual(500)
    }
  })

  it('quantizes 256-dim vectors to 260 bytes with accurate dot product', () => {
    const rawA = new Float32Array(768)
    const rawB = new Float32Array(768)
    for (let i = 0; i < DIMENSIONS; i++) {
      rawA[i] = Math.cos(i * 0.13)
      rawB[i] = Math.sin(i * 0.13)
    }
    const qA = prepareVector(rawA)
    const qB = prepareVector(rawB)
    const encA = encodeVector(qA)
    const encB = encodeVector(qB)

    expect(encA.byteLength).toBe(BYTES)
    const simSelf = dotEncoded(
      qA,
      new DataView(encA.buffer, encA.byteOffset, encA.byteLength),
    )
    const simOther = dotEncoded(
      qA,
      new DataView(encB.buffer, encB.byteOffset, encB.byteLength),
    )
    expect(simSelf).toBeGreaterThan(0.99)
    expect(simOther).toBeLessThan(0.25)
  })

  it('encodes BPE tokens, space markers, byte fallback, and bos/eos bounds', () => {
    const tokenizer = GemmaTokenizer.fromJson({
      added_tokens: [
        { id: 2, content: '<bos>' },
        { id: 1, content: '<eos>' },
        { id: 3, content: '<unk>' },
      ],
      model: {
        vocab: {
          '<pad>': 0,
          '<eos>': 1,
          '<bos>': 2,
          '<unk>': 3,
          '▁': 10,
          'c': 11,
          'i': 12,
          'a': 13,
          'o': 14,
          'ci': 15,
          'cia': 16,
          'ciao': 17,
          '▁ciao': 18,
          '<0xF0>': 20,
          '<0x9F>': 21,
          '<0x98>': 22,
          '<0x80>': 23,
        },
        merges: ['c i', 'ci a', 'cia o', '▁ ciao'],
      },
    })

    expect(tokenizer.encode(' ciao', 16)).toEqual([2, 18, 1])
    // Emoji falls back cleanly to UTF-8 byte tokens.
    expect(tokenizer.encode('😀', 16)).toEqual([2, 20, 21, 22, 23, 1])
    // Respects maxTokens budget keeping <bos> and <eos>.
    expect(tokenizer.encode(' ciao ciao', 3)).toEqual([2, 18, 1])
  })
})
