// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

// Quantized 260-byte vector codec (4-byte float32 scale + 256 signed int8s),
// matching Recall's VectorCodec format.

export const DIMENSIONS = 256
export const BYTES = 4 + DIMENSIONS

export function prepareVector(full: ArrayLike<number>): Float32Array {
  const out = new Float32Array(DIMENSIONS)
  let norm = 0
  for (let i = 0; i < DIMENSIONS; i++) {
    const v = full[i] ?? 0
    out[i] = v
    norm += v * v
  }
  const inv = norm > 0 ? 1 / Math.sqrt(norm) : 0
  for (let i = 0; i < DIMENSIONS; i++) {
    out[i] *= inv
  }
  return out
}

export function encodeVector(vector: Float32Array): Uint8Array {
  if (vector.length !== DIMENSIONS) {
    throw new Error(`expected ${DIMENSIONS} values`)
  }
  let max = 0
  for (let i = 0; i < DIMENSIONS; i++) {
    max = Math.max(max, Math.abs(vector[i]))
  }
  const scale = max > 0 ? Math.fround(max / 127) : 1
  const bytes = new Uint8Array(BYTES)
  const view = new DataView(bytes.buffer)
  view.setFloat32(0, scale, true)
  for (let i = 0; i < DIMENSIONS; i++) {
    const q = Math.min(127, Math.max(-127, Math.round(vector[i] / scale)))
    view.setInt8(4 + i, q)
  }
  return bytes
}

export function dotEncoded(
  query: Float32Array,
  view: DataView,
  offset = 0,
): number {
  const scale = view.getFloat32(offset, true)
  let sum = 0
  const base = offset + 4
  for (let i = 0; i < DIMENSIONS; i++) {
    sum += query[i] * view.getInt8(base + i)
  }
  return sum * scale
}

export function bytesToBase64(bytes: Uint8Array): string {
  let binary = ''
  for (let i = 0; i < bytes.length; i++) {
    binary += String.fromCharCode(bytes[i])
  }
  return btoa(binary)
}

export function base64ToBytes(b64: string): Uint8Array {
  const binary = atob(b64)
  const out = new Uint8Array(binary.length)
  for (let i = 0; i < binary.length; i++) {
    out[i] = binary.charCodeAt(i)
  }
  return out
}
