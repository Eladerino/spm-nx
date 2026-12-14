#!/usr/bin/env python3
# Fits the [touchlog] lines (dk_diag.txt touchlog=1, virtual_remote.cpp) into the numbers
# Touch Tippi needs, one result per aspect mode and boot (4:3 or widescreen).
#
# Why it exists: the game turns the KPAD position into Tippi's on-screen pointer in
# wpadMain, which nobody has decompiled, so the touch mapping was tuned by judging where
# the cursor sat under a finger. The log records the game's own answer instead: each line
# has the finger's panel pixels, the position the port fed, and the game's copy of that
# position with the pointer it derived. A straight-line fit per axis gives the game's gain.
#
# Turning game units into pixels needs a ruler. Y is used: Brandon's Nov 10 hands-on found
# the pointer tracking the finger exactly on Y, so the pointer's Y extent at the edge of
# the game's picture is that picture's half-height in game units. If the game's 2D units
# are square (an assumption; one corner touch on the console confirms it), the half-width
# follows from the picture's shape, and the X factor below is what fed X should be
# multiplied by for the pointer to land under the finger. A factor of 1.000 means the
# current code is already right for that mode.
#
# Usage: touch-fit.py stderr.log [more logs...]
import re
import sys

LINE = re.compile(
    r"\[touchlog\] (\d+) (drag|release) aspect (\d+) wide (\d) surface (\d+)x(\d+) "
    r"finger (-?[\d.]+),(-?[\d.]+) fed (-?[\d.]+),(-?[\d.]+) "
    r"game kpad (-?[\d.]+),(-?[\d.]+) dpd (-?\d+) pointing (-?[\d.]+),(-?[\d.]+)"
)
ASPECT_NAMES = {0: "4:3", 1: "16:9", 2: "Fill", 3: "Cinematic"}
ASPECT_RATIOS = {0: 4 / 3, 1: 16 / 9, 3: 2.39}  # Fill takes the surface's own shape
MATCH = 1e-3  # fed and the game's copy are the same float, printed to 4 places


def parse(paths):
    rows = []
    for path in paths:
        with open(path, errors="replace") as f:
            for text in f:
                m = LINE.search(text)
                if m:
                    g = m.groups()
                    rows.append({
                        "seq": int(g[0]), "phase": g[1], "aspect": int(g[2]), "wide": int(g[3]),
                        "w": int(g[4]), "h": int(g[5]),
                        "finger": (float(g[6]), float(g[7])), "fed": (float(g[8]), float(g[9])),
                        "kpad": (float(g[10]), float(g[11])), "point": (float(g[13]), float(g[14])),
                    })
    return rows


def pairs(rows):
    """(finger, fed, pointing) triples: each drag line's fed value with the later line
    whose game copy equals it. The copy trails by one sample (virtual_remote.cpp says
    why); matching on the value rather than the position keeps a dropped line from
    shifting every pair after it."""
    out = []
    for i, row in enumerate(rows):
        if row["phase"] != "drag":
            continue
        for later in rows[i + 1:i + 4]:
            if later["seq"] <= row["seq"]:
                break
            if all(abs(later["kpad"][a] - row["fed"][a]) < MATCH for a in (0, 1)):
                out.append((row, later["point"]))
                break
    return out


def fit(xs, ys):
    n = len(xs)
    mx, my = sum(xs) / n, sum(ys) / n
    sxx = sum((x - mx) ** 2 for x in xs)
    if sxx == 0:
        return None
    gain = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sxx
    offset = my - gain * mx
    worst = max(abs(y - (gain * x + offset)) for x, y in zip(xs, ys))
    return gain, offset, worst


def picture(aspect, wide, w, h):
    """The game's view in panel pixels, the same arithmetic as the touch code."""
    window = w / h
    ratio = ASPECT_RATIOS.get(aspect, window)
    pic_h = w / ratio if ratio >= window else h
    view_w = min(pic_h * ratio, pic_h * (16 / 9 if wide else 4 / 3))
    return view_w, pic_h


def main(paths):
    rows = parse(paths)
    if not rows:
        print("no [touchlog] lines with game data found")
        return 1
    matched = pairs(rows)
    drags = sum(1 for r in rows if r["phase"] == "drag")
    print(f"{len(rows)} lines, {drags} drag samples, {len(matched)} paired with the game's copy")
    groups = {}
    for row, point in matched:
        groups.setdefault((row["aspect"], row["wide"], row["w"], row["h"]), []).append((row, point))
    for (aspect, wide, w, h), items in sorted(groups.items()):
        name = f"{ASPECT_NAMES.get(aspect, aspect)}, {'widescreen' if wide else '4:3'} boot, {w}x{h}"
        if len(items) < 20:
            print(f"\n{name}: only {len(items)} pairs, drag longer for a fit")
            continue
        view_w, pic_h = picture(aspect, wide, w, h)
        fits = []
        for a in (0, 1):
            fits.append(fit([r["fed"][a] for r, _ in items], [p[a] for _, p in items]))
        span = [(min(r["finger"][a] for r, _ in items), max(r["finger"][a] for r, _ in items)) for a in (0, 1)]
        print(f"\n{name}: {len(items)} pairs, finger X {span[0][0]:.0f}-{span[0][1]:.0f}, Y {span[1][0]:.0f}-{span[1][1]:.0f} px")
        if None in fits:
            print("  a drag that never moved on one axis cannot be fitted; drag corner to corner")
            continue
        for label, (gain, offset, worst) in zip("XY", fits):
            print(f"  game {label}: pointing = {gain:.3f} * fed {offset:+.3f}   (worst miss {worst:.3f})")
        # Pointer units at the picture's edge, from the finger-to-fed line the code uses.
        fed_x_edge = [r["fed"][0] / ((r["finger"][0] - w / 2) / (view_w / 2)) for r, _ in items
                      if abs(r["finger"][0] - w / 2) > view_w / 8]
        fed_y_edge = [r["fed"][1] / ((r["finger"][1] - h / 2) / (pic_h / 2)) for r, _ in items
                      if abs(r["finger"][1] - h / 2) > pic_h / 8]
        if not fed_x_edge or not fed_y_edge:
            print("  the drag stayed near the centre; reach toward the edges for the factors")
            continue
        edge_x = fits[0][0] * sum(fed_x_edge) / len(fed_x_edge)
        edge_y = fits[1][0] * sum(fed_y_edge) / len(fed_y_edge)
        want_x = edge_y * view_w / pic_h
        print(f"  pointer at the picture's edge: X {edge_x:.1f}, Y {edge_y:.1f} game units")
        print(f"  X factor on fed X (Y as the ruler, square units assumed): {want_x / edge_x:.3f}")
    return 0


if __name__ == "__main__":
    if len(sys.argv) < 2:
        print(__doc__ if __doc__ else "usage: touch-fit.py stderr.log [more logs...]")
        sys.exit(2)
    sys.exit(main(sys.argv[1:]))
