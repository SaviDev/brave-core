// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

// Builds addresses that open a page at the passage a search found, using text
// fragments (#:~:text=). If the page no longer has the passage, the browser
// ignores the fragment and opens the page from the top.

const SENTENCE_SPLIT = /(?<=[.!?…])\s+|(?<=[。！？])/u
const MIN_WORDS = 5
const MAX_EXACT_WORDS = 12
const EDGE_WORDS = 5
const TAIL_WORDS = 8
const CONTEXT_WORDS = 2
const STEM = 5

function stems(text: string): string[] {
  const plain = text.normalize('NFD').replace(/\p{M}/gu, '').toLowerCase()
  return (plain.match(/[\p{L}\p{Nd}]+/gu) ?? [])
    .filter((word) => word.length > 2)
    .map((word) => word.slice(0, STEM))
}

function wordsOf(text: string): string[] {
  return text.split(/\s+/u).filter((word) => word.length > 0)
}

// The sentence sharing most words with the query; the first one if none does.
export function bestSentence(passage: string, query: string): string {
  const all = passage
    .split(SENTENCE_SPLIT)
    .map((sentence) => sentence.trim())
    .filter((sentence) => sentence.length > 0)
  const long = all.filter(
    (sentence) => wordsOf(sentence).length >= MIN_WORDS || sentence.length > 40,
  )
  const wanted = new Set(stems(query))
  let best = ''
  let bestScore = -1
  for (const sentence of long.length > 0 ? long : all) {
    const found = new Set(stems(sentence).filter((stem) => wanted.has(stem)))
    if (found.size > bestScore) {
      best = sentence
      bestScore = found.size
    }
  }
  return best
}

function encode(words: string[]): string {
  // A dash has a meaning of its own in a text directive.
  return encodeURIComponent(words.join(' ')).replace(/-/g, '%2D')
}

// The longest run of query words in the sentence, tied to the words around it so
// that it can't match elsewhere on the page.
function queryWordsDirective(words: string[], query: string): string | null {
  const wanted = new Set(stems(query))
  const isWanted = words.map((word) =>
    stems(word).some((stem) => wanted.has(stem)),
  )
  let start = 0
  let end = 0
  for (let from = 0; from < words.length; from++) {
    let to = from
    while (isWanted[to]) {
      to++
    }
    if (to - from > end - start) {
      start = from
      end = to
    }
    from = to
  }
  const before = words.slice(Math.max(0, start - CONTEXT_WORDS), start)
  const after = words.slice(end, end + CONTEXT_WORDS)
  if (end === start || before.length + after.length === 0) {
    return null
  }
  const prefix = before.length > 0 ? `${encode(before)}-,` : ''
  const suffix = after.length > 0 ? `,-${encode(after)}` : ''
  return `text=${prefix}${encode(words.slice(start, end))}${suffix}`
}

// `isExcerpt` says that the passage was cut at a fixed length, so its first
// and last words may be incomplete.
export function urlAtPassage(
  url: string,
  passage: string | null,
  query: string,
  isExcerpt = false,
): string {
  if (!passage) {
    return url
  }
  const text = isExcerpt ? wordsOf(passage).slice(1, -1).join(' ') : passage
  const words = wordsOf(bestSentence(text.toWellFormed(), query))
  if (words.length === 0) {
    return url
  }
  const directives: string[] = []
  if (words.length > MAX_EXACT_WORDS) {
    directives.push(
      `text=${encode(words.slice(0, EDGE_WORDS))},${encode(words.slice(-EDGE_WORDS))}`,
    )
  } else {
    directives.push(`text=${encode(words)}`)
  }
  // Saved text can have a heading joined to the start of a sentence, which
  // matches nothing on the page: its end still does.
  if (words.length > TAIL_WORDS) {
    directives.push(`text=${encode(words.slice(-TAIL_WORDS))}`)
  }
  const queryWords = queryWordsDirective(words, query)
  if (queryWords) {
    directives.push(queryWords)
  }
  return `${url}${url.includes('#') ? '' : '#'}:~:${directives.join('&')}`
}
