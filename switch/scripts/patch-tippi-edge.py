#!/usr/bin/env python3
"""Patch the copied generated pointer test so Tippi can choose what lies past a 16:9 picture's edge.

func_80246F08 answers whether the pointer is on the target Tippi's light has found, and says no outside a fixed
part of the view. This puts one object at the top of its body; its destructor, on whichever return, turns that no
into a yes on a wider picture (runtime/src/spm_tippi_edge.cpp, rules in runtime/include/tippi_edge.h). At 16:9 and
4:3 the answer stays the game's own.

Works on the build's copy of wiicompiled/generated, before or after the other patches. A missing
anchor fails the build.
"""
import pathlib
import sys

DEFN = 'extern "C" void func_80246F08(CpuContext* MKW_RESTRICT ctx)'
# The object's size has to be the runtime's own, so its member is here too.
DECL = 'struct SpmTippiEdge { explicit SpmTippiEdge(CpuContext* ctx); ~SpmTippiEdge(); CpuContext* ctx_; };'
HOOK = '    SpmTippiEdge spmTippiEdge(ctx);'


def main() -> int:
    if len(sys.argv) != 2:
        print('usage: patch-tippi-edge.py <generated dir>', file=sys.stderr)
        return 1
    shards = sorted((pathlib.Path(sys.argv[1]) / 'build_shards' / 'base_common').glob('*.cpp'))
    targets = [p for p in shards if DEFN in p.read_text(encoding='utf-8', errors='replace')]
    if len(targets) != 1:
        print(f'patch-tippi-edge: {len(targets)} shards define func_80246F08, expected 1', file=sys.stderr)
        return 1
    target = targets[0]
    lines = target.read_text(encoding='utf-8').splitlines(keepends=True)
    if any(HOOK in line for line in lines):
        print(f'patch-tippi-edge: {target.name} already patched')
        return 0
    ending = '\r\n' if lines[0].endswith('\r\n') else '\n'
    at = next(i for i, line in enumerate(lines) if DEFN in line)
    brace = next((i for i in range(at, min(at + 3, len(lines))) if lines[i].rstrip().endswith('{')), None)
    if brace is None:
        print('patch-tippi-edge: the body does not open where expected', file=sys.stderr)
        return 1
    lines.insert(brace + 1, HOOK + ending)
    lines.insert(at, DECL + ending)
    target.write_text(''.join(lines), encoding='utf-8')
    print(f'patch-tippi-edge: patched {target.name}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
