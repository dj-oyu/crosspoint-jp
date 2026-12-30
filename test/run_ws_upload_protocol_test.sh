#!/usr/bin/env bash
set -euo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build/ws_upload_protocol"
BINARY="$BUILD_DIR/WsUploadProtocolTest"
mkdir -p "$BUILD_DIR"
CXX_BIN="${CXX:-}"
if [ -z "$CXX_BIN" ] && command -v c++ >/dev/null 2>&1; then CXX_BIN=c++; elif [ -z "$CXX_BIN" ] && command -v zig >/dev/null 2>&1; then CXX_BIN="zig c++"; fi
if [ -z "$CXX_BIN" ]; then echo "run_ws_upload_protocol_test.sh: no C++ compiler found (need c++ or zig c++)" >&2; exit 127; fi
# shellcheck disable=SC2086
$CXX_BIN -std=c++20 -O2 -Wall -Wextra -pedantic -I"$ROOT_DIR" "$ROOT_DIR/test/ws_upload_protocol/WsUploadProtocolTest.cpp" -o "$BINARY"
"$BINARY" "$@"
