#!/usr/bin/env python3
"""Patch the copied generated dispDraw so the 2D exact map cull can skip a callback.

build-switch.sh copies wiicompiled/generated into the build tree; this script
edits that copy (never the translator output in the repo). It finds the one
shard that defines func_8005B088 (dispDraw), declares the runtime hook
SpmMapCull2dSkip (wiicompiled/runtime/src/map_cull_2d.cpp) next to the
definition, and wraps the body single indirect draw-callback call:

    if (!SpmMapCull2dSkip(ctr, r27, r4, r28)) {
        InvokeIndirectCpu(ctr, ctx);
    }

ctr is the callback address, r27 the camera id, r4 the callback parameter
(the MapObj for the USA map-object callback) and r28 the display entry, all
C locals the translated code already loaded. The diag switch defaults off,
so off is one relaxed atomic load per callback and the callback runs exactly
as unpatched. This is the clean form of the Dec 12 instrument wrap: no
census, callback-table or null-diagnostic hooks ride it.

Anchors come from the guest address, so they survive regeneration; the shard
file name is a content hash and is found by search, not assumed. Every
anchor hard-fails unless it matches exactly as expected, a partially patched
body fails the build, and an exactly patched body is left alone.
"""
import pathlib
import re
import sys

FUNC = "func_8005B088"
DECL = 'extern "C" bool SpmMapCull2dSkip(uint32_t target, uint32_t camId, uint32_t param, uint32_t entry);'
CB_LINE = "    InvokeIndirectCpu(ctr, ctx);"
CB_ENTER = "    if (!SpmMapCull2dSkip(ctr, r27, r4, r28)) {"
CB_EXIT = "    }"
CONTROL_RE = re.compile(r"^\s*(if|else|for|while)\b")


def fail(msg):
    print(f"patch-mapcull2d: {msg}", file=sys.stderr)
    return 1


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: patch-mapcull2d.py <generated dir>", file=sys.stderr)
        return 1
    gen = pathlib.Path(sys.argv[1])
    shards = sorted((gen / "build_shards" / "base_common").glob("*.cpp"))
    targets = [p for p in shards
               if f'extern "C" void {FUNC}(' in p.read_text(encoding="utf-8", errors="replace")]
    if len(targets) != 1:
        return fail(f"{len(targets)} shards define {FUNC}, expected 1")
    target = targets[0]
    lines = target.read_text(encoding="utf-8").splitlines(keepends=True)
    ending = "\r\n" if lines and lines[0].endswith("\r\n") else "\n"
    starts = [(l.split("(", 1)[0].split()[-1], i) for i, l in enumerate(lines)
              if l.startswith('extern "C" void func_')]
    span = None
    for k, (name, start) in enumerate(starts):
        if name == FUNC:
            span = (start, starts[k + 1][1] if k + 1 < len(starts) else len(lines))
    if span is None:
        return fail(f"{FUNC} definition line not found in {target.name}")
    start, end = span
    body = [l.rstrip("\r\n") for l in lines[start:end]]
    ours = [i for i, l in enumerate(body) if "SpmMapCull2dSkip(" in l]
    hits = [i for i, l in enumerate(body) if l == CB_LINE]
    if len(hits) != 1:
        return fail(f"{FUNC}: indirect call line matched {len(hits)} times, expected 1")
    idx = hits[0]
    if ours:
        if (ours == [idx - 1] and body[idx - 1] == CB_ENTER and body[idx + 1] == CB_EXIT
                and DECL in [l.rstrip("\r\n") for l in lines]):
            print(f"patch-mapcull2d: {target.name} already patched")
            return 0
        return fail(f"{FUNC} has a partial or moved mapcull2d patch: re-copy the generated tree")
    if sum(1 for l in body if l.strip() == "return;") != 1:
        return fail(f"{FUNC} does not have exactly 1 return statement")
    if body[idx - 1].strip() != "ctx->ctr = ctr;":
        return fail(f"{FUNC}: indirect call not preceded by the ctr assignment")
    prev = body[idx - 1]
    if CONTROL_RE.match(prev) and not prev.rstrip().endswith(("{", ";")):
        return fail(f"{FUNC}: callback anchor is under a braceless control header")
    for reg in (4, 27, 28):
        if not any(l.strip() == f"uint32_t r{reg} = ctx->gpr[{reg}];" for l in body[:idx]):
            return fail(f"{FUNC}: r{reg} is not a C local loaded before the indirect call")
    body.insert(idx + 1, CB_EXIT)
    body.insert(idx, CB_ENTER)
    lines[start:end] = [l + ending for l in body]
    if DECL not in [l.rstrip("\r\n") for l in lines]:
        lines.insert(start, DECL + ending)
    target.write_text("".join(lines), encoding="utf-8")
    print(f"patch-mapcull2d: patched {target.name} {FUNC} callback at body line {idx}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
