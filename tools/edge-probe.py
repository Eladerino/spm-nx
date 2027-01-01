#!/usr/bin/env python3
"""Find what stops Tippi from targeting past the 16:9 view's edge, by running the game on a PC.

    python tools/wide-survey.py setup --from C:\\path\\to\\the\\spm\\tree     once, in a tree kept for tests
    powershell -ExecutionPolicy Bypass -File tools\\build-spm.ps1 -EdgeProbe
    python tools/edge-probe.py run                                            about three minutes
    python tools/edge-probe.py report autotest\\edge-probe-...\\calls.txt      the report again, no game

The run warps a private copy to Flipside and walks Mario along the street in short steps, so that houses come to lie
across the edge. At each stop the scripted pointer rests in the middle, then just inside and just outside the view's
edge on both sides. Every call the game makes there is counted, and every change to Tippi's own work memory is put down
to the function that made it. What she does with a house under the pointer happens at some of the stops and not at
others; what the edge stops happens at some spots inside it and at none outside. The report lists the second kind.
Off screen and muted. report.txt holds addresses, names from MAP.txt and numbers, no pictures and no game data; the
pictures stay in the run's folder.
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
INSIDE, OUTSIDE = 0.92, 1.08
HEIGHT = -0.1  # a little above the middle: on the houses, clear of the ground and the signs
START_MS, FIRST_MS, REST_MS = 45000, 2000, 1700  # she needs a moment to fly out at the first
AWAY_MS, WALK_MS, STAND_MS = 2000, 700, 600  # she flies back before Mario can walk
STEPS = ('DOWN',) * 4 + ('UP',) * 6  # the remote is held sideways: its DOWN is the screen's right


def script():
    """The input script, the spots in order as (x, y) in views, and when it is over in ms."""
    events = [f'{ms}:TWO:100' for ms in range(1000, 36000, 2000)]
    spots, now = [], START_MS
    for step in (None, *STEPS):
        if step:
            events.append(f'{now + AWAY_MS}:{step}:{WALK_MS}')
            now += AWAY_MS + WALK_MS + STAND_MS
        for x in (0.0, INSIDE, OUTSIDE, -INSIDE, -OUTSIDE):
            rest = FIRST_MS if x == 0 else REST_MS
            events.append(f'{now}:P{x * GAIN:.4f}_{HEIGHT * GAIN:.4f}:{rest}')
            spots.append((x, HEIGHT))
            now += rest
    return ','.join(events), spots, now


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
    """[{x, y, control, mario, place, seen}], x and y in views; seen: {what happened: how early in the frame}"""
    spots = []
    for line in Path(path).read_text(encoding='utf-8', errors='replace').splitlines():
        part = line.split()
        if line.startswith('spot ') and len(part) >= 9:
            spots.append(dict(x=float(part[1]) / GAIN, y=float(part[2]) / GAIN, control=int(part[4]), frames=int(part[6]),
                              mario=float(part[8]), place=' '.join(part[9:]), seen={}))
        elif not spots:
            continue
        elif part[0] == 'write' and len(part) == 5:
            spots[-1]['seen'][part[3], part[1], part[2]] = 0
        elif part[0] == 'holds' and len(part) == 2:
            spots[-1]['seen']['holds', part[1]] = 0
        elif len(part) == 5 and int(part[2]) >= spots[-1]['frames'] / 2:
            count, nonzero, first = map(int, part[2:])
            spots[-1]['seen']['calls', part[0], part[1]] = first
            if nonzero >= 0.95 * count:
                spots[-1]['seen']['gets something from', part[0], part[1]] = first
            elif nonzero <= 0.05 * count:
                spots[-1]['seen']['gets 0 from', part[0], part[1]] = first
    return spots


def report(spots, names=None):
    names = names or {}

    def call(address):
        return f'{address} {names[address]}' if address in names else address

    def words(what):
        if what[0] == 'holds':
            return f"Tippi's work +{what[1]} is not 0"
        if what[0] in ('sets', 'clears', 'changes'):
            return f"{call(what[1])} {what[0]} Tippi's work +{what[2]}"
        return f'{call(what[1])} {what[0]} {call(what[2])}'

    lines = [f'{len(spots)} spots counted at {", ".join(sorted({s["place"] for s in spots})) or "no map"}, '
             f'{len(script()[1])} planned, Tippi NOT out at {sum(s["control"] for s in spots)}']
    spots = [s for s in spots if not s['control']]
    middle = [s['seen'] for s in spots if abs(s['x']) < 0.5]
    inside = [s['seen'] for s in spots if 0.5 <= abs(s['x']) < 1]
    outside = [s['seen'] for s in spots if abs(s['x']) >= 1]
    lines.append('Mario stood at ' + ', '.join(f'{x:g}' for x in dict.fromkeys(round(s['mario']) for s in spots)))
    lines.append(f'{len(middle)} spots in the middle, {len(inside)} inside the edge, {len(outside)} outside')
    if len(inside) < 8 or len(outside) < 8:
        return '\n'.join(lines + ['NO ANSWER: too few spots with Tippi out'])

    def count(side):
        return collections.Counter(what for seen in side for what in seen)

    mid, near, far = count(middle), count(inside), count(outside)
    when = {}
    for seen in middle + inside + outside:
        for what, first in seen.items():
            when[what] = min(first, when.get(what, first))
    lost = {w for w in near if near[w] >= 3 and not far[w]}
    instead = {w for w in far if far[w] == len(outside) and near[w] <= len(inside) - 3}
    both = {w for w in near if 3 <= near[w] <= len(inside) - 3 and 3 <= far[w] <= len(outside) - 3}
    gone = {w[2] for w in lost if w[0] == 'calls'} - {w[2] for w in far if w[0] == 'calls'}  # nobody runs these outside

    def show(title, which, most):
        lines.extend(['', f'{title} ({len(which)})'])
        for w in sorted(which, key=lambda w: (-max(near[w], len(inside) - near[w] if w in instead else 0), when[w], w))[:most]:
            lines.append(f'  inside {near[w]} of {len(inside)}, outside {far[w]} of {len(outside)}, middle {mid[w]} of {len(middle)}, '
                         f'call {when[w]}: {words(w)}')

    writes = ('sets', 'clears', 'changes', 'holds')
    show('ONLY INSIDE, in her work memory: what the edge takes away', {w for w in lost if w[0] in writes}, 30)
    show('ONLY INSIDE, by a function that runs outside too: where it is decided', {w for w in lost if w[0] not in writes and w[1] not in gone}, 40)
    show('ONLY INSIDE, by a function that only runs there: what follows', {w for w in lost if w[0] not in writes and w[1] in gone}, 20)
    show('ALWAYS OUTSIDE, not always inside: what happens instead', instead, 30)
    show('AT SOME STOPS ON BOTH SIDES: something under the pointer, seen past the edge too', both, 30)
    if not lost and not instead:
        lines += ['', 'NO ANSWER: nothing stops at the edge. ' + ('Something was under the pointer on both sides.' if both else 'Nothing was ever under the pointer.')]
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
    presses, spots, over = script()
    end = over // 1000 + 15
    env = survey.survey_env('1560x720')  # a 19.5:9 phone's shape
    counted = out.with_suffix('.calls')
    env['SPM_EDGE_PROBE'] = str(counted)
    print(f'about {end} seconds', flush=True)
    code = subprocess.run([sys.executable, str(ROOT / 'tools/play-script.py'), '--map', 'mac_02', '--gsw0', str(args.story),
                           '--door', 'dokan_1', '--input', presses, '--seconds', str(args.seconds or end),
                           '--shots', ','.join(map(str, range(50, end, 2))), '--out', str(out)], cwd=ROOT, env=env).returncode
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
