#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build/txt_page_layout"
BINARY="$BUILD_DIR/TxtPageLayoutTest"

mkdir -p "$BUILD_DIR"

echo "Building TxtPageLayout test..."
c++ -std=c++20 -O2 -Wall -Wextra -pedantic -I"$ROOT_DIR/lib/Txt" \
  "$ROOT_DIR/test/txt_page_layout/TxtPageLayoutTest.cpp" -o "$BINARY"

echo "Running TxtPageLayout test..."
"$BINARY" "$@"
