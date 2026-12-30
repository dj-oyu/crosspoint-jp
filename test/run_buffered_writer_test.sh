#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build/buffered_writer"
BINARY="$BUILD_DIR/BufferedWriterTest"

mkdir -p "$BUILD_DIR"

CXX_BIN="${CXX:-}"
if [ -z "$CXX_BIN" ] && command -v c++ >/dev/null 2>&1; then
  CXX_BIN=c++
elif [ -z "$CXX_BIN" ] && command -v zig >/dev/null 2>&1; then
  CXX_BIN="zig c++"
fi
if [ -z "$CXX_BIN" ]; then
  echo "run_buffered_writer_test.sh: no C++ compiler found (need c++ or zig c++)" >&2
  exit 127
fi
# shellcheck disable=SC2086
$CXX_BIN -std=c++20 -O2 -Wall -Wextra -pedantic \
  -I"$ROOT_DIR/lib/Memory" \
  "$ROOT_DIR/test/buffered_writer/BufferedWriterTest.cpp" -o "$BINARY"
"$BINARY" "$@"
