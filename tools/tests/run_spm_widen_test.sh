#!/bin/bash
# Screen effects on wide screens, checked without a phone or the game. Needs any C++20 compiler.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; OUT="$(mktemp -d)"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -I"$ROOT/wiicompiled/aurora-main/lib" "$ROOT/tools/tests/spm_widen_test.cpp" -o "$OUT/spm_widen_test"
"$OUT/spm_widen_test"
