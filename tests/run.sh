#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
build_dir=$(mktemp -d)
trap 'rm -rf "$build_dir"' EXIT
${CXX:-g++} -std=c++11 -Wall -Wextra -Werror -Wno-unused-parameter -g -O1 \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -Itests/stubs -Isrc tests/protocol_test.cpp -o "$build_dir/protocol_test"
"$build_dir/protocol_test"
