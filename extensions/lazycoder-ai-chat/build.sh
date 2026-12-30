#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
clang --target=wasm32 -O2 -nostdlib -Wl,--no-entry -Wl,--export-dynamic \
  -o extension.wasm src/extension.c
python3 scripts/inject_metadata.py extension.wasm
