#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build/file_name_order"
BINARY="$BUILD_DIR/FileNameOrderTest"

mkdir -p "$BUILD_DIR"

echo "Building FileNameOrder test..."
c++ -std=c++20 -O2 -Wall -Wextra -pedantic -I"$ROOT_DIR/lib/FsHelpers" \
  "$ROOT_DIR/test/file_name_order/FileNameOrderTest.cpp" -o "$BINARY"

echo "Running FileNameOrder test..."
"$BINARY" "$@"
