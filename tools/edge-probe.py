#!/usr/bin/env python3
"""Find what stops Tippi from targeting past the 16:9 view's edge, by running the game on a PC.

    python tools/wide-survey.py setup --from C:\\path\\to\\the\\spm\\tree     once, in a tree kept for tests
    powershell -ExecutionPolicy Bypass -File tools\\build-spm.ps1 -EdgeProbe
    python tools/edge-probe.py run                                            about two and a half minutes
    python tools/edge-probe.py report autotest\\edge-probe-...\\calls.txt      the report again, no game

The run warps a private copy to Flipside, rests the scripted pointer just inside and just outside the view's edge, left
and right at two heights, twice over, and counts every call the game makes at each spot. The report lists the calls
that only happen on one side of the edge and who made them: the test for the edge sits in a function that still runs
on both sides but stops calling something, or starts to. Off screen and muted. report.txt holds addresses, names from
MAP.txt and numbers, no pictures and no game data; the pictures stay in the run's folder.
"""
import argparse
import collections
import datetime
import importlib.util
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GAIN = 0.5275  # the pointer value that puts the cursor on the view's edge (the phone recording of Jan 1, 13 stills)
INSIDE, OUTSIDE = (0.90, 0.96), (1.06, 1.12)
HEIGHTS = (0.25, -0.35)
START_MS, REST_MS = 45000, 3000


def script():
    """The input script, and the spots in order as (x, y) in views."""
    events = [f'{ms}:TWO:100' for ms in range(1000, 36000, 2000)]
    spots = [(side * x, y) for _ in range(2) for y in HEIGHTS for side in (1, -1)
             for x in (INSIDE[0], OUTSIDE[0], INSIDE[1], OUTSIDE[1])]
    for i, (x, y) in enumerate(spots):
        events.append(f'{START_MS + i * REST_MS}:P{x * GAIN:.4f}_{y * GAIN:.4f}:{REST_MS}')
    return ','.join(events), spots


def symbols():
    names = []
    for name in ('MAP.txt', 'MAP_rel.txt'):
        path = ROOT / 'wiicompiled/projects/spm' / name
        for line in path.read_text(encoding='utf-8', errors='replace').splitlines() if path.is_file() else []:
            found = re.match(r'([0-9A-Fa-f]{8})\s+(\S+)', line)
            if found and not found.group(2).startswith(('func_', 'fn_', 'rel_')):
                names.append((found.group(1).upper(), found.group(2)))
    return dict(names)


def read(path):
    """[(x, y, control, place, frames, {(caller, callee): (count, nonzero, first)})], x and y in views"""
    spots = []
    for line in Path(path).read_text(encoding='utf-8', errors='replace').splitlines():
        part = line.split()
        if line.startswith('spot ') and len(part) >= 7:
            spots.append((float(part[1]) / GAIN, float(part[2]) / GAIN, int(part[4]), ' '.join(part[7:]), int(part[6]), {}))
        elif spots and len(part) == 5:
            spots[-1][5][part[0], part[1]] = tuple(map(int, part[2:]))
    return spots


def report(spots, names=None):
    names = names or {}

    def call(address):
        return f'{address} {names[address]}' if address in names else address

    lines = [f'{len(spots)} spots counted at {spots[0][3] if spots else "no map"}']
    groups = collections.defaultdict(lambda: ([], []))  # one side at one height: what ran inside, what ran outside
    for x, y, control, place, frames, calls in spots:
        lines.append(f'  {x:+.2f} across, {y:+.2f} down: {len(calls)} kinds of call, {"Tippi is NOT out" if control else "Tippi is out"}')
        if not control:
            groups['right' if x > 0 else 'left', round(y, 1)][abs(x) > 1].append((frames, calls))
    groups = {k: v for k, v in groups.items() if len(v[0]) >= 2 and len(v[1]) >= 2}
    if not groups:
        return '\n'.join(lines + ['NO ANSWER: no side of the screen was counted both inside and outside the edge with Tippi out'])

    found = collections.defaultdict(list)  # (kind, caller, callee) -> how early in the frame, in each group
    gone = collections.Counter()  # functions nobody calls any more on one side of the edge, by group count
    for inside, outside in groups.values():
        keys = {k for _, calls in inside + outside for k in calls}

        def rate(side, key):
            return [calls.get(key, (0, 0, 0))[0] / frames for frames, calls in side]

        def returns(side, key):
            return [calls[key][1] / calls[key][0] if key in calls else -1 for _, calls in side]

        totals = {}
        for key in keys:
            a, b = totals.setdefault(key[1], ([0] * len(inside), [0] * len(outside)))
            for n, r in enumerate(rate(inside, key)):
                a[n] += r
            for n, r in enumerate(rate(outside, key)):
                b[n] += r
        for address, (a, b) in totals.items():
            if (min(a) >= 0.5 and max(b) <= 0.02) or (min(b) >= 0.5 and max(a) <= 0.02):
                gone[address] += 1
        for key in keys:
            a, b = rate(inside, key), rate(outside, key)
            kind = 'stops' if min(a) >= 0.5 and max(b) <= 0.02 else 'starts' if min(b) >= 0.5 and max(a) <= 0.02 else None
            if not kind and min(a + b) >= 0.5:
                a, b = returns(inside, key), returns(outside, key)
                kind = 'now returns 0' if min(a) >= 0.95 and 0 <= max(b) <= 0.05 else 'no longer returns 0' if min(b) >= 0.95 and 0 <= max(a) <= 0.05 else None
            if kind:
                found[kind, *key].append(min(calls[key][2] for _, calls in inside + outside if key in calls))

    lines.append(f'{len(groups)} sides and heights compared (right and left, upper and lower)')
    if not found:
        return '\n'.join(lines + ['NO ANSWER: nothing the game calls changes at the edge, so the test sits inside one function that calls '
                                  'the same things either way, or nothing was under the pointer'])
    # The callers that run on both sides are where it is decided; what those no longer call is only the result.
    decided = {k: v for k, v in found.items() if not gone[k[1]]}
    lines += ['', 'WHERE IT IS DECIDED: the caller runs on both sides of the edge. Most places first, then the earliest in the frame.']
    for (kind, caller, callee), when in sorted(decided.items(), key=lambda kv: (-len(kv[1]), min(kv[1])))[:60]:
        lines.append(f'  {len(when)} of {len(groups)}, call {min(when)}: {call(caller)} -> {call(callee)} {kind} outside the edge')
    rest = sorted((k for k in found if k not in decided), key=lambda k: (-len(found[k]), min(found[k])))
    lines += ['', f'WHAT FOLLOWS FROM IT: {len(rest)} calls below those']
    lines += [f'  {len(found[k])} of {len(groups)}: {call(k[1])} -> {call(k[2])} {k[0]}' for k in rest[:60]]
    return '\n'.join(lines)


def run(args):
    spec = importlib.util.spec_from_file_location('survey', ROOT / 'tools/wide-survey.py')
    survey = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(survey)
    shards = ROOT / 'wiicompiled/generated/build_shards'
    problems = [p for p in survey.missing() if not p.startswith(('toolchain', 'wiicompiled/Dep'))] + survey.stage_play()
    if not any('edge_probe_hook.h' in p.read_text(encoding='utf-8', errors='replace') for p in shards.rglob('*.cpp')):
        problems.append('this tree is not hooked: build it with tools\\build-spm.ps1 -EdgeProbe')
    if problems:
        print('\n'.join(problems))
        return 1
    out = ROOT / 'autotest' / f'edge-probe-{datetime.datetime.now():%Y%m%d-%H%M%S}'
    out.parent.mkdir(exist_ok=True)
    presses, spots = script()
    end = (START_MS + len(spots) * REST_MS) // 1000 + 15
    env = survey.survey_env('1560x720')  # a 19.5:9 phone's shape
    counted = out.with_suffix('.calls')
    env['SPM_EDGE_PROBE'] = str(counted)
    print(f'about {end} seconds', flush=True)
    code = subprocess.run([sys.executable, str(ROOT / 'tools/play-script.py'), '--map', 'mac_02', '--gsw0', str(args.story),
                           '--door', 'dokan_1', '--input', presses, '--seconds', str(args.seconds or end),
                           '--shots', ','.join(map(str, range(40, 100, 2))), '--out', str(out)], cwd=ROOT, env=env).returncode
    if code or not counted.is_file():
        print(f'FAILED: exit {code}, {"no calls were written, see" if not code else "see"} {out / "run.log"}')
        return 1
    counted.replace(out / 'calls.txt')
    text = f'# Pointer at the edge\ncommit {survey.commit()}\n' + report(read(out / 'calls.txt'), symbols())
    (out / 'report.txt').write_text(text + '\n', encoding='utf-8')
    print(text + f'\n\nSend back: {out / "report.txt"}')
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('step', choices=['run', 'report'])
    ap.add_argument('file', nargs='?', help='report: the calls.txt of a run')
    ap.add_argument('--story', type=int, default=225, help='run: how far the story is; Tippi has to be with Mario')
    ap.add_argument('--seconds', type=int, help='run: stop after this long')
    args = ap.parse_args()
    if args.step == 'run':
        return run(args)
    if not args.file:
        ap.error('report needs the calls.txt of a run')
    print(report(read(args.file), symbols()))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
