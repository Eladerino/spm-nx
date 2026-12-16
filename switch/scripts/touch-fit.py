#!/usr/bin/env python3
# Fits Touch Tippi calibration data, one axis at a time. Neither axis is
# ever used as the ruler for the other.
#
# Inputs and units
# ----------------
# [touchlog] lines (dk_diag.txt touchlog=1, virtual_remote.cpp) give, per
# drag sample, the finger in surface pixels, the KPAD position the port fed
# the game (already multiplied by the calibration scale in a widescreen
# boot), and the game's own copy of an earlier fed position with the
# pointer it derived ("pointing", in the game's own units). The game's copy
# trails by one sample, so each drag line is paired with the later line
# whose game copy equals its fed value. Release lines carry finger 0,0 and
# are used only as carriers of that trailing copy, never as finger samples.
#
# Finger positions are converted with the touch code's own letterbox
# arithmetic to centre-referenced picture coordinates u: u = -1 at the
# left/top edge of the mapped view, 0 at its centre, +1 at the right/bottom
# edge (X uses the mapped view width, Y the picture height). A panel
# fraction offset of 0.02 is 0.04 in u. The log fit per axis is
#     pointing_units = slope * u + offset
# by least squares, with out-of-view samples (|u| > 1) and clamped
# plateaus (the pointer pinned at one value while u keeps moving) excluded
# and counted, never silently fitted.
#
# What the log alone cannot say
# -----------------------------
# "pointing" is in game units, and nothing in the log states how many of
# those units make a picture edge on either axis. Inventing that number,
# or borrowing it from the other axis, is exactly the mistake this script
# replaces: the earlier version used Y as the ruler on a claim that Y
# tracked exactly, which the Nov 11, 2026 session refuted (guest Y gain
# about 1.89 uncompensated). So a per-mille suggestion from the log needs
# an independent edge anchor for that axis:
#   --edge-x / --edge-y   pointing units from centre to picture edge, read
#                         from a hold whose pointer sat on that edge, or
#   a clamped plateau at BOTH extremes of that axis, which states the
#                         edge and centre directly.
# Without one, the script reports the guest conversion (slope, offset,
# residuals) and refuses to name a scale.
#
# Displayed holds are the other, screenshot-based route, and need no game
# units at all: --holds FILE with one observation per line,
#     x <finger_u> <displayed_u>      (or y ...)
# where both numbers are the centre-referenced u above (finger from the
# [touchtrace]/[touchlog] line for the hold, displayed from the pointer
# centre measured in the screenshot: (pixel - centre) / half extent of
# the mapped view on X, of the picture on Y). Blank lines and # comments
# are skipped.
#
# Correction direction
# --------------------
# The feed is fed = scale * u, so an effective displayed gain g (slope in
# u per u; 1.0 is perfect) is cancelled by scale' = scale / g: a pointer
# that overshoots (g > 1) gets a SMALLER per-mille scale. The current
# scale is read from [touchtrace] lines when they state one value, else
# --xscale/--yscale (compiled defaults 575/525). A 4:3 boot applies no
# scale in code, so its factor is reported as hypothetical, not a knob.
# An offset is reported and flagged on its own; it is never folded into
# the gain, because no scale change fixes a displaced centre.
#
# Usage: touch-fit.py [--edge-x N] [--edge-y N] [--centre-x N]
#                     [--centre-y N] [--xscale N] [--yscale N]
#                     [--holds FILE] stderr.log [more logs...]
import argparse
import math
import re
import sys

LINE = re.compile(
    r"\[touchlog\] (\d+) (drag|release) aspect (\d+) wide (\d) surface (\d+)x(\d+) "
    r"finger (-?[\d.]+),(-?[\d.]+) fed (-?[\d.]+),(-?[\d.]+) "
    r"game kpad (-?[\d.]+),(-?[\d.]+) dpd (-?\d+) pointing (-?[\d.]+),(-?[\d.]+)"
)
TRACE = re.compile(
    r"\[touchtrace\] (down|move|up) frac=\((-?[\d.]+), (-?[\d.]+)\) "
    r"posPre=\((-?[\d.]+), (-?[\d.]+)\) posPost=\((-?[\d.]+), (-?[\d.]+)\) "
    r"xscale=(\d+) yscale=(\d+) wide=(\d)"
)
ASPECT_NAMES = {0: "4:3", 1: "16:9", 2: "Fill", 3: "Cinematic"}
ASPECT_RATIOS = {0: 4 / 3, 1: 16 / 9, 3: 2.39}  # Fill takes the surface shape
MATCH = 1e-3  # fed and the game copy are the same float, printed to 4 places
OFFSET_FLAG_U = 0.04  # 0.02 of the picture, the November noise floor


def parse(paths):
    rows, traces = [], []
    for path in paths:
        with open(path, errors="replace") as f:
            for text in f:
                m = LINE.search(text)
                if m:
                    g = m.groups()
                    rows.append({
                        "seq": int(g[0]), "phase": g[1], "aspect": int(g[2]),
                        "wide": int(g[3]), "w": int(g[4]), "h": int(g[5]),
                        "finger": (float(g[6]), float(g[7])),
                        "fed": (float(g[8]), float(g[9])),
                        "kpad": (float(g[10]), float(g[11])),
                        "dpd": int(g[12]),
                        "point": (float(g[13]), float(g[14])),
                    })
                    continue
                t = TRACE.search(text)
                if t:
                    traces.append({"xscale": int(t.group(8)),
                                   "yscale": int(t.group(9)),
                                   "wide": int(t.group(10))})
    return rows, traces


def pairs(rows):
    """(drag row, pointing) pairs. Each drag line's fed value is matched to
    the later line whose game copy equals it; that later line may be the
    release line, whose own finger 0,0 is never used."""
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


def picture_u(row):
    """Centre-referenced u per axis, the touch code's own arithmetic:
    X against the mapped view width, Y against the picture height."""
    w, h = row["w"], row["h"]
    window = w / h
    ratio = ASPECT_RATIOS.get(row["aspect"], window)
    pic_h = w / ratio if ratio >= window else float(h)
    pic_w = pic_h * ratio
    view_w = min(pic_w, pic_h * (16 / 9 if row["wide"] else 4 / 3))
    return ((row["finger"][0] - w / 2) / (view_w / 2),
            (row["finger"][1] - h / 2) / (pic_h / 2))


def fit_line(xs, ys):
    n = len(xs)
    mx, my = sum(xs) / n, sum(ys) / n
    sxx = sum((x - mx) ** 2 for x in xs)
    if sxx == 0:
        return None
    slope = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sxx
    offset = my - slope * mx
    resid = [y - (slope * x + offset) for x, y in zip(xs, ys)]
    return {"n": n, "slope": slope, "offset": offset,
            "rms": math.sqrt(sum(r * r for r in resid) / n),
            "worst": max(abs(r) for r in resid),
            "u_min": min(xs), "u_max": max(xs)}


def split_plateaus(samples):
    """samples: [(u, value)]. Returns (kept, plateau_count, edge, centre).

    A plateau is at least 3 samples pinned within tolerance of an extreme
    value while u spans more than 0.05: the guest clamp, not data about
    the gain. Holds repeated at one spot span no u and are kept. The edge
    is inferred only when BOTH extremes plateau; one pinned side states
    neither the edge distance nor the centre."""
    if len(samples) < 6:
        return samples, 0, None, None
    values = [v for _, v in samples]
    lo, hi = min(values), max(values)
    tol = max((hi - lo) * 0.005, 1e-9)
    pinned = []
    for extreme in (lo, hi):
        group = [s for s in samples if abs(s[1] - extreme) <= tol]
        if len(group) >= 3 and max(u for u, _ in group) - min(u for u, _ in group) > 0.05:
            pinned.append((extreme, group))
    if not pinned:
        return samples, 0, None, None
    drop = {id(s) for _, group in pinned for s in group}
    kept = [s for s in samples if id(s) not in drop]
    edge = centre = None
    if len(pinned) == 2:
        edge, centre = (hi - lo) / 2, (hi + lo) / 2
    return kept, len(samples) - len(kept), edge, centre


def report_axis(label, kind, samples, current, wide, edge=None, centre=None,
                edge_source=None):
    """One axis, start to finish. samples are (u, value); value is game
    pointing units for the log, displayed u for holds (edge 1)."""
    in_view = [s for s in samples if abs(s[0]) <= 1.001]
    out_count = len(samples) - len(in_view)
    kept, plateau_count, p_edge, p_centre = split_plateaus(in_view)
    if edge is None and p_edge is not None:
        edge, centre, edge_source = p_edge, p_centre, "clamped-plateaus"
    print(f"  {label} {kind}: samples={len(samples)} out_of_view={out_count} "
          f"clamped_plateau={plateau_count} fitted={len(kept)}")
    if len(kept) < 3:
        print(f"  {label}: too few in-view, unclamped samples for a fit")
        return None
    f = fit_line([u for u, _ in kept], [v for _, v in kept])
    if f is None or f["u_max"] - f["u_min"] < 0.2:
        print(f"  {label}: the drag never moved enough on this axis; "
              f"drag corner to corner")
        return None
    units = "units" if kind == "log" else "u"
    print(f"  {label} fit: n={f['n']} slope={f['slope']:.4f} {units}/u "
          f"offset={f['offset']:+.4f} {units} rms={f['rms']:.4f} "
          f"worst={f['worst']:.4f} u_range={f['u_min']:.3f}..{f['u_max']:.3f}")
    if edge is None:
        print(f"  {label}: no edge anchor for this axis (no --edge-{label.lower()}, "
              f"no plateaus at both extremes), so no per-mille scale is named; "
              f"the other axis is not a ruler")
        return f
    if centre is None:
        centre = 0.0
    sign = 1.0 if f["slope"] >= 0 else -1.0
    gain = abs(f["slope"]) / edge
    offset_u = sign * (f["offset"] - centre) / edge
    suggested = int(round(current / gain)) if gain > 0 else None
    knob = "" if wide else " (4:3 boot: code applies no scale, hypothetical)"
    print(f"  {label} effective_gain={gain:.4f} offset_u={offset_u:+.4f} "
          f"rms_u={f['rms'] / edge:.4f} worst_u={f['worst'] / edge:.4f} "
          f"current_permille={current} suggested_permille={suggested} "
          f"edge={edge:.4f} edge_source={edge_source}{knob}")
    if abs(offset_u) > OFFSET_FLAG_U:
        print(f"  {label} OFFSET FLAGGED: centre is displaced by "
              f"{offset_u:+.4f} u; a scale change cannot fix this, and the "
              f"gain above was fitted with the offset kept separate")
    f.update(gain=gain, offset_u=offset_u, suggested=suggested)
    return f


def current_scales(traces, wide, args):
    seen = {(t["xscale"], t["yscale"]) for t in traces if t["wide"] == wide}
    if wide and len(seen) == 1:
        return seen.pop(), "touchtrace"
    if not wide:
        return (1000, 1000), "unscaled 4:3 boot"
    return (args.xscale, args.yscale), "arguments/defaults"


def main(argv=None):
    ap = argparse.ArgumentParser(description="Independent-axes Touch Tippi fit")
    ap.add_argument("logs", nargs="*")
    ap.add_argument("--edge-x", type=float)
    ap.add_argument("--edge-y", type=float)
    ap.add_argument("--centre-x", type=float)
    ap.add_argument("--centre-y", type=float)
    ap.add_argument("--xscale", type=int, default=575)
    ap.add_argument("--yscale", type=int, default=525)
    ap.add_argument("--holds")
    ap.add_argument("--holds-wide", type=int, default=1,
                    help="boot the holds came from: 1 widescreen, 0 4:3")
    args = ap.parse_args(argv)
    if not args.logs and not args.holds:
        ap.error("give a log, --holds, or both")
    rows, traces = parse(args.logs) if args.logs else ([], [])
    if args.logs and not rows:
        print("no [touchlog] lines with game data found")
        return 1
    if rows:
        matched = pairs(rows)
        drags = sum(1 for r in rows if r["phase"] == "drag")
        print(f"{len(rows)} touchlog lines, {drags} drag samples, "
              f"{len(matched)} paired with the game copy, "
              f"{len(traces)} touchtrace lines")
        groups = {}
        for row, point in matched:
            groups.setdefault((row["aspect"], row["wide"], row["w"], row["h"]),
                              []).append((row, point))
        for (aspect, wide, w, h), items in sorted(groups.items()):
            scales, source = current_scales(traces, wide, args)
            print(f"\n{ASPECT_NAMES.get(aspect, aspect)}, "
                  f"{'widescreen' if wide else '4:3'} boot, {w}x{h}: "
                  f"{len(items)} pairs, current scales {scales[0]}/{scales[1]} "
                  f"({source})")
            us = [picture_u(r) for r, _ in items]
            edges = (args.edge_x, args.edge_y)
            centres = (args.centre_x, args.centre_y)
            for a, label in enumerate("XY"):
                report_axis(label, "log",
                            [(us[i][a], items[i][1][a]) for i in range(len(items))],
                            scales[a], wide, edges[a], centres[a],
                            "argument" if edges[a] is not None else None)
    if args.holds:
        samples = {"x": [], "y": []}
        with open(args.holds, errors="replace") as f:
            for number, text in enumerate(f, 1):
                text = text.split("#", 1)[0].strip()
                if not text:
                    continue
                parts = text.replace(",", " ").split()
                if len(parts) != 3 or parts[0].lower() not in samples:
                    print(f"holds line {number} skipped, want 'x|y finger_u "
                          f"displayed_u': {text!r}")
                    continue
                samples[parts[0].lower()].append((float(parts[1]), float(parts[2])))
        wide = args.holds_wide
        scales, source = current_scales(traces, wide, args)
        print(f"\ndisplayed holds, {'widescreen' if wide else '4:3'} boot, "
              f"current scales {scales[0]}/{scales[1]} ({source})")
        for a, label in enumerate("XY"):
            if samples[label.lower()]:
                report_axis(label, "holds", samples[label.lower()], scales[a],
                            wide, edge=1.0, centre=0.0, edge_source="displayed-u")
    return 0


if __name__ == "__main__":
    sys.exit(main())
