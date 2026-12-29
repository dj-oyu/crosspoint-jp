#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

CXX="${CXX:-c++}"
"$CXX" -std=c++20 -O2 -Wall -Wextra -pedantic \
  -Ilib/Logging \
  test/bench/BenchTest.cpp -o /tmp/bench_test

echo "Running Bench test..."
/tmp/bench_test
