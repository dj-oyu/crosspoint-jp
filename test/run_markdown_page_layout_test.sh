#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build/markdown_page_layout"
BINARY="$BUILD_DIR/MarkdownPageLayoutTest"

mkdir -p "$BUILD_DIR"

echo "Building MarkdownPageLayout test..."
c++ -std=c++20 -O2 -Wall -Wextra -pedantic -I"$ROOT_DIR/lib/Txt" -I"$ROOT_DIR/test/txt_page_layout" \
  "$ROOT_DIR/test/markdown_page_layout/MarkdownPageLayoutTest.cpp" -o "$BINARY"

echo "Running MarkdownPageLayout test..."
"$BINARY" "$@"
