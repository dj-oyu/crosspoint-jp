#!/bin/bash
set -euo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build/http_request_parser"
mkdir -p "$BUILD_DIR"
if command -v c++ >/dev/null 2>&1; then CXX_BIN="c++"
elif command -v zig >/dev/null 2>&1; then CXX_BIN="zig c++"
elif command -v uv >/dev/null 2>&1; then
  ZIG_BIN="$(uv run --no-project --with ziglang python -c 'import ziglang, os; print(os.path.join(os.path.dirname(ziglang.__file__), "zig"))' 2>/dev/null | tail -1)"
  CXX_BIN="$ZIG_BIN c++"
else
  echo "run_http_request_parser_test.sh: no C++ compiler found (need c++, zig, or uv)" >&2; exit 127
fi
# shellcheck disable=SC2086
$CXX_BIN -std=c++20 -O2 -Wall -Wextra -pedantic -I"$ROOT_DIR" \
  "$ROOT_DIR/test/http_request_parser/HttpRequestParserTest.cpp" -o "$BUILD_DIR/HttpRequestParserTest"
"$BUILD_DIR/HttpRequestParserTest"
