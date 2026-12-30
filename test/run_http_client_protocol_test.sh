#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build/http_client_protocol"
mkdir -p "${BUILD_DIR}"

CXX="${CXX:-c++}"
"${CXX}" -std=c++20 -O2 -Wall -Wextra -pedantic \
  -I"${ROOT_DIR}" \
  -I"${ROOT_DIR}/src/network" \
  -I"${ROOT_DIR}/lib/Serialization" \
  "${ROOT_DIR}/test/http_client_protocol/HttpClientProtocolTest.cpp" \
  -o "${BUILD_DIR}/HttpClientProtocolTest"

"${BUILD_DIR}/HttpClientProtocolTest"
