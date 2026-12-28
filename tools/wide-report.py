#!/usr/bin/env python3
"""Where the game still draws for a 4:3 picture, map by map, from a sweep run with SPM_WIDE_LOG=1.

    SPM_WIDE_LOG=1 SPM_SWEEP_WINDOW=1280x720 python tools/sweep-spm-maps.py ...    (16:9)
    SPM_WIDE_LOG=1 SPM_SWEEP_WINDOW=1560x720 python tools/sweep-spm-maps.py ...    (a 19.5:9 phone)
    python tools/wide-report.py <the sweep's folder>

Lists the 4:3 cameras and what ends at the 4:3 edge, then the maps where most of the picture's margin was never
drawn (the sweep clears to magenta: see its results.json). A map can stop short on purpose: look at its shot.
"""
import collections
import json
import re
import sys
from pathlib import Path

LINE = re.compile(r'\[wide\] (.+?) (-?\d+) (-?\d+) (-?\d+) (-?\d+) x([\d.]+)')


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    folder = Path(sys.argv[1])
    print(report(folder))


def report(folder):
    """The report's text. A sweep keeps its lines in launch-*.err.log and the game's own console.log; both are read."""
    out = []
    say = out.append
    cameras, sized = collections.defaultdict(set), collections.defaultdict(dict)
    for log in sorted([*folder.rglob('launch-*.err.log'), *folder.rglob('console.log')]):
        current = '(before the first map)'
        for line in log.read_text(encoding='utf-8', errors='replace').splitlines():
            if line.startswith('[wide] map '):
                current = line.split()[-1]
            elif found := LINE.search(line):
                what, a, b, c, d = found.group(1), *map(int, found.group(2, 3, 4, 5))
                if 'camera' in what and 'copy' not in what and 1300 < a < 1370 and c >= 600:
                    cameras['flat' if what.startswith('2D') else '3D'].add(current)
                elif what == '4:3 sized':
                    sized[current][f'{a / 100:.2f} to {c / 100:.2f} across, {b / 100:.2f} to {d / 100:.2f} up'] = True
    for kind, maps in sorted(cameras.items()):
        say(f'4:3 {kind} camera over the whole screen, {len(maps)} maps: {" ".join(sorted(maps))}')
    say(f'\nSized for 4:3 in a 16:9 view, {len(sized)} maps:')
    for name, boxes in sorted(sized.items()):
        say(f'  {name}: ' + '; '.join(list(boxes)[:6]) + (f'; {len(boxes) - 6} more' if len(boxes) > 6 else ''))
    results = folder / 'results.json'
    if results.is_file():
        bare = [(r.get('undrawn') or 0, r['map']) for r in json.loads(results.read_text(encoding='utf-8'))['results']]
        say('\nPicture nothing drew on, 1% and up:')
        for share, name in sorted(bare, reverse=True):
            if share >= 0.01:
                say(f'  {name}: {share:.0%}')
    return '\n'.join(out)


if __name__ == '__main__':
    main()
