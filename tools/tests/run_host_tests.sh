#!/bin/bash
# Rules that need no phone, Switch or game to check: screen effects on wide screens, and which CPU cores the
# game keeps to, and actors waiting past the 4:3 edge. Needs any C++20 compiler.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; OUT="$(mktemp -d)"
for test in spm_widen fast_cores stage_wings; do
  "${CXX:-c++}" -std=c++20 -Wall -Wextra -I"$ROOT/wiicompiled/aurora-main/lib" -I"$ROOT/wiicompiled/runtime/include" \
    "$ROOT/tools/tests/${test}_test.cpp" -o "$OUT/$test"
  "$OUT/$test"
done
