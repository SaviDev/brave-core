// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

// Port of Recall's PageChunker: merges broken link fragments into paragraphs,
// removes repetitive navigation/menu runs, and splits pages into chunks sized
// for EmbeddingGemma (512 token window).

export const TARGET_CHARS = 1000
export const MAX_CHARS = 1500
export const DENSE_TARGET_CHARS = 350
export const DENSE_MAX_CHARS = 500

const SHORT_PIECE = 40
const NAV_ITEM = 20
const NAV_RUN = 5
const SENTENCE_END = /[.!?…:;»"”)。！？；：]$/u
const SENTENCE_SPLIT = /(?<=[.!?])\s+|(?<=[。！？])/u
const NO_SPACE_BEFORE = /\s+([,.;:!?)\]»”])/gu
const LETTER = /\p{L}/u
const LETTER_OR_DIGIT = /[\p{L}\p{Nd}]/u

export function chunkPage(rawText: string): string[] {
  return toChunks(paragraphs(rawText.split(/\r\n|\n|\r/)))
}

export function paragraphs(lines: string[]): string[] {
  const out: string[] = []
  let pieces: string[] = []
  const flush = () => {
    const kept = withoutNavigation(pieces)
    if (kept.length > 0) {
      const text = kept.join(' ').replace(NO_SPACE_BEFORE, '$1').trim()
      if (text.length >= 3) {
        out.push(text)
      }
    }
    pieces = []
  }
  for (const raw of lines) {
    const line = raw.trim()
    if (line.length === 0) {
      continue
    }
    const previous = pieces[pieces.length - 1]
    if (previous !== undefined && !belongsTogether(previous, line)) {
      flush()
    }
    pieces.push(line)
  }
  flush()
  return out
}

function isLowerCase(ch: string): boolean {
  return ch !== ch.toUpperCase() && ch === ch.toLowerCase()
}

function belongsTogether(previous: string, next: string): boolean {
  if (SENTENCE_END.test(previous) && previous.length >= SHORT_PIECE) {
    return false
  }
  const cp = next.codePointAt(0)
  if (cp === undefined) {
    return false
  }
  const first = String.fromCodePoint(cp)
  return (
    isLowerCase(first) ||
    !LETTER_OR_DIGIT.test(first) ||
    previous.length < SHORT_PIECE ||
    next.length < SHORT_PIECE
  )
}

function withoutNavigation(pieces: string[]): string[] {
  const out: string[] = []
  let i = 0
  while (i < pieces.length) {
    let j = i
    while (
      j < pieces.length &&
      pieces[j].length < NAV_ITEM &&
      !SENTENCE_END.test(pieces[j])
    ) {
      j++
    }
    if (j - i >= NAV_RUN) {
      i = j
    } else {
      const end = Math.max(j, i + 1)
      for (let k = i; k < end; k++) {
        out.push(pieces[k])
      }
      i = end
    }
  }
  return out
}

function toChunks(paras: string[]): string[] {
  const dense = isDense(paras)
  const target = dense ? DENSE_TARGET_CHARS : TARGET_CHARS
  const max = dense ? DENSE_MAX_CHARS : MAX_CHARS
  const units: string[] = []
  for (const para of paras) {
    if (para.length <= max) {
      units.push(para)
    } else {
      for (const s of para.split(SENTENCE_SPLIT)) {
        if (s.trim().length > 0) {
          units.push(s)
        }
      }
    }
  }
  const chunks: string[] = []
  let current = ''
  for (const unit of units) {
    if (current.length > 0 && current.length + unit.length + 1 > target) {
      chunks.push(current)
      current = ''
    }
    if (current.length > 0) {
      current += ' '
    }
    current += unit
    while (current.length > max) {
      chunks.push(current.substring(0, max))
      current = current.substring(max)
    }
  }
  if (current.trim().length > 0) {
    chunks.push(current.trim())
  }
  return chunks
}

function isDenseChar(cp: number): boolean {
  return (
    (cp >= 0x4e00 && cp <= 0x9fff) ||
    (cp >= 0x3400 && cp <= 0x4dbf) ||
    (cp >= 0xf900 && cp <= 0xfaff) ||
    (cp >= 0x3040 && cp <= 0x309f) ||
    (cp >= 0x30a0 && cp <= 0x30ff) ||
    (cp >= 0xac00 && cp <= 0xd7af)
  )
}

export function isDense(paras: string[]): boolean {
  let letters = 0
  let dense = 0
  for (const para of paras) {
    for (const ch of para) {
      if (!LETTER.test(ch)) {
        continue
      }
      letters++
      const cp = ch.codePointAt(0)
      if (cp !== undefined && isDenseChar(cp)) {
        dense++
      }
    }
  }
  return letters > 0 && dense * 3 >= letters
}
