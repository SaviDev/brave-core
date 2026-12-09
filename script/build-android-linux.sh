#!/usr/bin/env bash
set -euo pipefail

# Script di build Brave Android per Ubuntu 22.04/24.04 (VM Linux, CI o WSL2).
# Deve essere eseguito dentro <progetto>/src/brave.

if [[ "$(uname -s)" != "Linux" ]]; then
  echo "Errore: la compilazione Brave/Chromium Android richiede Linux x86-64 (non Windows/macOS)." >&2
  exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BRAVE_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
ROOT_DIR="$(cd "$BRAVE_DIR/../.." && pwd)"
TARGET_ARCH="${TARGET_ARCH:-arm64}"
BUILD_CONFIG="${BUILD_CONFIG:-Release}"
EXTRA_GN="${EXTRA_GN:-symbol_level:0}"

cd "$BRAVE_DIR"

FREE_GB=$(df -BG "$ROOT_DIR" | awk 'NR==2 {gsub("G","",$4); print $4}')
echo "Cartella progetto: $ROOT_DIR (spazio libero: ${FREE_GB} GB)"
if [[ "${FREE_GB:-0}" -lt 100 ]]; then
  echo "Avviso: Chromium Android richiede tipicamente >= 100 GB liberi (rilevati ${FREE_GB} GB)." >&2
fi

if ! command -v node >/dev/null 2>&1 || [[ "$(node -v)" != v26.* ]]; then
  echo "Errore: serve Node >= 26.13.1 < 27 (trovato: $(node -v 2>/dev/null || echo assente))." >&2
  exit 1
fi
if ! command -v pnpm >/dev/null 2>&1; then
  echo "Errore: serve pnpm >= 11.28.11." >&2
  exit 1
fi

echo "1/4 Installazione dipendenze JS..."
pnpm install --frozen-lockfile

echo "2/4 Checkout Chromium Android (--no-history --lean_sync)..."
pnpm run init --target_os=android --target_arch="$TARGET_ARCH" --no-history --lean_sync

echo "3/4 Installazione dipendenze di sistema Android (Ubuntu/Debian)..."
if [[ -f "$ROOT_DIR/src/build/install-build-deps.sh" ]]; then
  sudo "$ROOT_DIR/src/build/install-build-deps.sh" --android --no-prompt
fi

echo "4/4 Compilazione APK ($BUILD_CONFIG, arch=$TARGET_ARCH)..."
pnpm run build "$BUILD_CONFIG" \
  --target_os=android \
  --target_arch="$TARGET_ARCH" \
  --target_android_output_format=apk \
  --gn="$EXTRA_GN"

echo "APK generati in: $ROOT_DIR/src/out/"
find "$ROOT_DIR/src/out" -maxdepth 4 -name "*.apk" 2>/dev/null || true
