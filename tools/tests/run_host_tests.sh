#!/bin/bash
# Rules that need no phone, Switch or game to check: screen effects on wide screens, which CPU cores the
# game keeps to, actors waiting past the 4:3 edge, the FPS counter, the clock after another app, the dead output stream, the analog movement pair, how far out Tippi can choose, the PC survey of wide pictures and the PC test of the pointer past the edge. Needs any C++20 compiler and Python 3.
set -eo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; OUT="$(mktemp -d)"
for test in spm_widen fast_cores stage_wings fps_counter retrace_clock audio_stall omni_move tippi_edge edge_probe; do
  "${CXX:-c++}" -std=c++20 -Wall -Wextra -I"$ROOT/wiicompiled/aurora-main/lib" -I"$ROOT/wiicompiled/runtime/include" \
    "$ROOT/tools/tests/${test}_test.cpp" -o "$OUT/$test"
  "$OUT/$test"
done
python3 "$ROOT/tools/tests/wide_survey_test.py" | tail -1
python3 "$ROOT/tools/tests/edge_probe_test.py"
python3 "$ROOT/tools/tests/tippi_edge_test.py"
