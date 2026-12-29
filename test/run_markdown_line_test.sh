#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build/markdown_line"
BINARY="$BUILD_DIR/MarkdownLineTest"

mkdir -p "$BUILD_DIR"

SOURCES=(
  "$ROOT_DIR/test/markdown_line/MarkdownLineTest.cpp"
)

CXXFLAGS=(
  -std=c++20
  -O2
  -Wall
  -Wextra
  -pedantic
  -I"$ROOT_DIR/lib/Txt"
)

echo "Building MarkdownLine test..."
c++ "${CXXFLAGS[@]}" "${SOURCES[@]}" -o "$BINARY"

echo "Running MarkdownLine test..."
"$BINARY" "$@"
