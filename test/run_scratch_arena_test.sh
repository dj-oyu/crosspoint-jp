#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build/scratch_arena"
BINARY="$BUILD_DIR/ScratchArenaTest"

mkdir -p "$BUILD_DIR"

CXX_BIN="${CXX:-}"
if [ -z "$CXX_BIN" ] && command -v c++ >/dev/null 2>&1; then
  CXX_BIN=c++
elif [ -z "$CXX_BIN" ] && command -v zig >/dev/null 2>&1; then
  CXX_BIN="zig c++"
fi
if [ -z "$CXX_BIN" ]; then
  echo "run_scratch_arena_test.sh: no C++ compiler found (need c++ or zig c++)" >&2
  exit 127
fi
# shellcheck disable=SC2086
$CXX_BIN -std=c++20 -O2 -Wall -Wextra -pedantic \
  -I"$ROOT_DIR/lib" \
  "$ROOT_DIR/test/scratch_arena/ScratchArenaTest.cpp" -o "$BINARY"
"$BINARY" "$@"
