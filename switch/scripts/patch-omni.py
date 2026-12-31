#!/usr/bin/env python3
"""Patch the copied generated input sampler so a real stick can reach the game's movement.

func_80150128 is the sampler marioMain calls every frame: it invents MarioWork's pseudo-joystick
pair (+790/+791) from the direction buttons, then applies the game's own locks and axis masks.
This puts one object at the top of its body: the constructor only asks whether Mario is in 3D, and its destructor,
on whichever return, runs after all of that - with the omni switch on it overwrites the pair
with the stick vector VirtualRemote published for the frame (runtime/src/spm_omni.cpp), unless
the sampler left the pair at (0, 0), which is its lock/mask verdict. The rules are in
wiicompiled/runtime/include/omni_move.h; with the switch off the destructor returns at once and
the sampler's output is byte-for-byte the game's own.

Works on the build's copy of wiicompiled/generated, before or after the other patches. A missing
anchor fails the build.
"""
import pathlib
import sys

DEFN = 'extern "C" void func_80150128(CpuContext* MKW_RESTRICT ctx)'
DECL = 'struct SpmOmniSampler { explicit SpmOmniSampler(CpuContext* ctx); ~SpmOmniSampler(); };'
HOOK = '    SpmOmniSampler spmOmniSampler(ctx);'


def main() -> int:
    if len(sys.argv) != 2:
        print('usage: patch-omni.py <generated dir>', file=sys.stderr)
        return 1
    shards = sorted((pathlib.Path(sys.argv[1]) / 'build_shards' / 'base_common').glob('*.cpp'))
    targets = [p for p in shards if DEFN in p.read_text(encoding='utf-8', errors='replace')]
    if len(targets) != 1:
        print(f'patch-omni: {len(targets)} shards define func_80150128, expected 1', file=sys.stderr)
        return 1
    target = targets[0]
    lines = target.read_text(encoding='utf-8').splitlines(keepends=True)
    if any(HOOK in line for line in lines):
        print(f'patch-omni: {target.name} already patched')
        return 0
    ending = '\r\n' if lines[0].endswith('\r\n') else '\n'
    at = next(i for i, line in enumerate(lines) if DEFN in line)
    brace = next((i for i in range(at, min(at + 3, len(lines))) if lines[i].rstrip().endswith('{')), None)
    if brace is None:
        print('patch-omni: the body does not open where expected', file=sys.stderr)
        return 1
    lines.insert(brace + 1, HOOK + ending)
    lines.insert(at, DECL + ending)
    target.write_text(''.join(lines), encoding='utf-8')
    print(f'patch-omni: patched {target.name}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
