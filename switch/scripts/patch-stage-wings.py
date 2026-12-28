#!/usr/bin/env python3
"""Patch the copied generated animPoseDrawMtx so an actor's drawing can be moved past the picture's edge.

Every paper actor is drawn by func_800496B0 (animPoseDrawMtx). This puts one object at the top of its body, before
the translated code reads its registers: its constructor may move the matrix the actor is drawn with, and its
destructor, on whichever return, puts the matrix back. The rules are in wiicompiled/runtime/include/stage_wings.h and
the hook in runtime/src/spm_stage_wings.cpp; with the wings switch and widelog off it returns at once.

Works on the build's copy of wiicompiled/generated, before or after patch-anim-draw.py. A missing anchor fails the
build.
"""
import pathlib
import sys

DEFN = 'extern "C" void func_800496B0(CpuContext* MKW_RESTRICT ctx)'
DECL = ('struct SpmStageActor { explicit SpmStageActor(CpuContext* ctx); ~SpmStageActor(); '
        'uint32_t matrix = 0; uint32_t kept[3] = {}; };')
HOOK = '    SpmStageActor spmStageActor(ctx);'


def main() -> int:
    if len(sys.argv) != 2:
        print('usage: patch-stage-wings.py <generated dir>', file=sys.stderr)
        return 1
    shards = sorted((pathlib.Path(sys.argv[1]) / 'build_shards' / 'base_common').glob('*.cpp'))
    targets = [p for p in shards if DEFN in p.read_text(encoding='utf-8', errors='replace')]
    if len(targets) != 1:
        print(f'patch-stage-wings: {len(targets)} shards define func_800496B0, expected 1', file=sys.stderr)
        return 1
    target = targets[0]
    lines = target.read_text(encoding='utf-8').splitlines(keepends=True)
    if any(HOOK in line for line in lines):
        print(f'patch-stage-wings: {target.name} already patched')
        return 0
    ending = '\r\n' if lines[0].endswith('\r\n') else '\n'
    at = next(i for i, line in enumerate(lines) if DEFN in line)
    brace = next((i for i in range(at, min(at + 3, len(lines))) if lines[i].rstrip().endswith('{')), None)
    if brace is None:
        print('patch-stage-wings: the body does not open where expected', file=sys.stderr)
        return 1
    lines.insert(brace + 1, HOOK + ending)
    lines.insert(at, DECL + ending)
    target.write_text(''.join(lines), encoding='utf-8')
    print(f'patch-stage-wings: patched {target.name}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
