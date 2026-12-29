#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build/txt_to_html"
BINARY="$BUILD_DIR/TxtToHtmlTest"

mkdir -p "$BUILD_DIR"

SOURCES=(
  "$ROOT_DIR/test/txt_to_html/TxtToHtmlTest.cpp"
  "$ROOT_DIR/lib/Txt/TxtToHtml.cpp"
)

CXXFLAGS=(
  -std=c++20
  -O2
  -Wall
  -Wextra
  -pedantic
  -I"$ROOT_DIR/test/txt_to_html/stubs"
  -I"$ROOT_DIR/lib/Txt"
  -I"$ROOT_DIR/lib"
  -I"$ROOT_DIR/lib/Memory"
)

echo "Building TxtToHtml test..."
c++ "${CXXFLAGS[@]}" "${SOURCES[@]}" -o "$BINARY"

echo "Running TxtToHtml test..."
"$BINARY" "$@"
