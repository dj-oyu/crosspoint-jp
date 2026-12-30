#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build/captive_dns"
BINARY="$BUILD_DIR/CaptiveDnsTest"

mkdir -p "$BUILD_DIR"

c++ -std=c++20 -O2 -Wall -Wextra -pedantic -I"$ROOT_DIR/src" \
  "$ROOT_DIR/test/captive_dns/CaptiveDnsTest.cpp" -o "$BINARY"
"$BINARY" "$@"
