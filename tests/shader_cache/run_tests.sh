#!/bin/sh
# Host tests for the shader cache file (switch/deko/shaders.cpp).
# The real file is copied into the work dir with only its three SD-card
# paths rewritten to that dir; stubs/ stands in for deko3d, uam and the
# worker timing header. Nothing else about the source is touched, and the
# copy is checked to differ from the original on those three lines only.
set -eu
cd "$(dirname "$0")"
ROOT=$(cd ../.. && pwd)
WORK=$(mktemp -d /tmp/shader-cache-tests.XXXXXX)
echo "work dir: $WORK"
python3 - "$ROOT/switch/deko/shaders.cpp" "$WORK" <<'PY'
import pathlib, sys
src = pathlib.Path(sys.argv[1]).read_text()
work = sys.argv[2]
out = src
for sd, local in [
    ("/switch/spm-nx/UserData/dksh_cache.bin", f"{work}/dksh_cache.bin"),
    ("/switch/spm-nx/UserData/dksh_cache.clear", f"{work}/dksh_cache.clear"),
    ("/switch/spm-nx/UserData/Logs", f"{work}/Logs"),
]:
    assert out.count(sd) == 1, (sd, out.count(sd))
    out = out.replace(sd, local)
changed = [a for a, b in zip(src.splitlines(), out.splitlines()) if a != b]
assert len(changed) == 3, changed
pathlib.Path(work, "shaders_under_test.cpp").write_text(out)
PY
g++ -std=c++17 -Wall -Wextra -I stubs -I "$WORK" shader_cache_test.cpp -o "$WORK/shader_cache_test"
"$WORK/shader_cache_test"
