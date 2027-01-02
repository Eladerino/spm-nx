#!/usr/bin/env python3
"""Hook every translated function of a PC test tree, for tools/edge-probe.py.

    python tools/patch-edge-probe.py <generated dir>      (build-spm.ps1 -EdgeProbe does this)

Each function gets one object at the top of its body that says it began and, on whichever return, that it ended. With
SPM_EDGE_PROBE unset that is one test of a flag per call, but it also costs every small function its place in its
caller, so never run this on the tree a phone or Switch build copies its generated code from. Running it twice is fine.
"""
import pathlib
import re
import sys

PLAIN = re.compile(r'^extern "C" void (\w+)\(CpuContext\* MKW_RESTRICT ctx\)\s*$')
# The same function again with its registers as arguments; it has no ctx to read a result from.
DIRECT = re.compile(r'^extern "C" MKW_PPC_(?:NO_INLINE|ALWAYS_INLINE_BODY) [\w ]+?\b(\w+)\(.*\)\s*$')
ADDRESS = re.compile(r'(?<![0-9A-Fa-f])(8[0-9A-Fa-f]{7})(?![0-9A-Fa-f])')
INCLUDE = '#include "edge_probe_hook.h"'


def patch(text):
    """The hooked text, how many functions were hooked, and the names that hold no address."""
    if INCLUDE in text:
        return text, 0, []
    lines = text.splitlines(keepends=True)
    out, hooked, nameless, i = [], 0, [], 0
    while i < len(lines):
        plain = PLAIN.match(lines[i])
        found = plain or DIRECT.match(lines[i])
        out.append(lines[i])
        i += 1
        if not found or i >= len(lines) or lines[i].strip() != '{':
            continue
        address = ADDRESS.search(found.group(1).replace('_', ' '))
        if not address:
            nameless.append(found.group(1))
            continue
        ending = '\r\n' if lines[i].endswith('\r\n') else '\n'
        out.append(lines[i])
        out.append(f'    SpmEdgeProbe spmEdgeProbe(0x{address.group(1).upper()}u, {"&ctx->gpr[3]" if plain else "nullptr"});{ending}')
        hooked += 1
        i += 1
    if not hooked:
        return text, 0, nameless
    # A shard is many functions one after the other, each with includes of its own, so the last include may come after the
    # first hook. Right after the first include is before them all, and the header needs nothing else.
    first = next((n for n, line in enumerate(out) if line.startswith('#include')), -1)
    ending = '\r\n' if out[0].endswith('\r\n') else '\n'
    out.insert(first + 1, INCLUDE + ending)
    return ''.join(out), hooked, nameless


def main():
    if len(sys.argv) != 2:
        print('usage: patch-edge-probe.py <generated dir>', file=sys.stderr)
        return 1
    shards = sorted((pathlib.Path(sys.argv[1]) / 'build_shards').rglob('*.cpp'))
    files = hooked = before = 0
    nameless = []
    for path in shards:
        with path.open(encoding='utf-8', newline='') as f:
            old = f.read()
        before += INCLUDE in old
        new, count, names = patch(old)
        nameless += names
        if count:
            with path.open('w', encoding='utf-8', newline='') as f:
                f.write(new)
            files += 1
            hooked += count
    print(f'patch-edge-probe: {hooked} functions hooked in {files} files, {before} files were done before')
    if nameless:
        print(f'patch-edge-probe: {len(nameless)} left out, no address in the name: {" ".join(nameless[:10])}')
    if hooked + before == 0:
        print('patch-edge-probe: nothing to hook here', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
