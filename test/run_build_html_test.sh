#!/usr/bin/env bash
set -euo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if command -v python3 >/dev/null 2>&1; then
  PYTHON=python3
elif command -v uv >/dev/null 2>&1; then
  PYTHON="uv run --no-project python3"
else
  echo "run_build_html_test.sh: no python3 or uv found" >&2
  exit 127
fi
# shellcheck disable=SC2086
$PYTHON "$ROOT_DIR/test/build_html/test_minify.py" "$@"
