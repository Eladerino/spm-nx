#!/usr/bin/env python3
# Synthetic tests for touch-fit.py: known gains, offsets, clamps and
# release/out-of-view lines in, exact suggestions out. No axis may move
# the other, and a log with no edge anchor may not name a scale.
# Run: touch-fit-test.py [path to touch-fit.py]
import subprocess
import sys
import tempfile
from pathlib import Path

FIT = sys.argv[1] if len(sys.argv) > 1 else str(Path(__file__).with_name("touch-fit.py"))
CHECKS = []


def check(name, ok, detail=""):
    CHECKS.append(ok)
    print(f"{'PASS' if ok else 'FAIL'} {name}" + (f"  {detail}" if detail and not ok else ""))


def make_log(path, point, us=None, aspect=1, wide=1, w=1280, h=720,
             scales=(575, 525), extra=()):
    """Diagonal drag on a 16:9 panel unless told otherwise. point(ux, uy)
    returns the game pointing pair. The game copy trails one sample, the
    release line carries the last copy with finger 0,0, exactly as
    virtual_remote.cpp logs it. extra holds (ux, uy) samples appended
    before the release, for out-of-view points."""
    if us is None:
        us = [i / 10 for i in range(-10, 11)]
    samples = [(u, u) for u in us] + list(extra)
    lines = [f"[touchtrace] down frac=(0.5000, 0.5000) posPre=(0.0000, 0.0000) "
             f"posPost=(0.0000, 0.0000) xscale={scales[0]} yscale={scales[1]} wide={wide}"]
    fed = [(ux * (scales[0] / 1000 if wide else 1), uy * (scales[1] / 1000 if wide else 1))
           for ux, uy in samples]
    # Finger pixels from u, inverting the letterbox for the tested shapes:
    # 16:9 wide fills 1280x720; 4:3 is 960 wide centred, full height.
    view_w = 1280 if wide else 960
    prev_fed, prev_point = (9.0, 9.0), (0.0, 0.0)
    for i, ((ux, uy), f) in enumerate(zip(samples, fed)):
        px, py = w / 2 + ux * view_w / 2, h / 2 + uy * h / 2
        lines.append(
            f"[touchlog] {i} drag aspect {aspect} wide {wide} surface {w}x{h} "
            f"finger {px:.1f},{py:.1f} fed {f[0]:.4f},{f[1]:.4f} "
            f"game kpad {prev_fed[0]:.4f},{prev_fed[1]:.4f} dpd 1 "
            f"pointing {prev_point[0]:.3f},{prev_point[1]:.3f} cursor 1")
        prev_fed, prev_point = f, point(ux, uy)
    lines.append(
        f"[touchlog] {len(samples)} release aspect {aspect} wide {wide} surface {w}x{h} "
        f"finger 0.0,0.0 fed {fed[-1][0]:.4f},{fed[-1][1]:.4f} "
        f"game kpad {prev_fed[0]:.4f},{prev_fed[1]:.4f} dpd 1 "
        f"pointing {prev_point[0]:.3f},{prev_point[1]:.3f} cursor 1")
    Path(path).write_text("\n".join(lines) + "\n")


def run(*args):
    r = subprocess.run([sys.executable, FIT, *args], capture_output=True, text=True)
    print(r.stdout, end="")
    if r.returncode != 0:
        print(r.stderr, end="")
    return r


def main():
    with tempfile.TemporaryDirectory() as d:
        d = Path(d)
        # Perfect tracking, edges 400 (X) and 200 (Y) game units, Y pointing
        # up-positive (negative slope) to prove sign handling. Release 0,0
        # is in every log; if it were fitted, nothing here would be exact.
        make_log(d / "perfect.log", lambda x, y: (400 * x, -200 * y))
        r = run("--edge-x", "400", "--edge-y", "200", str(d / "perfect.log"))
        check("perfect X no change", "X effective_gain=1.0000" in r.stdout
              and "suggested_permille=575" in r.stdout, r.stdout)
        check("perfect Y no change", "Y effective_gain=1.0000" in r.stdout
              and "suggested_permille=525" in r.stdout, r.stdout)

        # Known gain 1.2 on Y only: Y scale must shrink 525/1.2 = 438,
        # X must not move.
        make_log(d / "y12.log", lambda x, y: (400 * x, -240 * y))
        r = run("--edge-x", "400", "--edge-y", "200", str(d / "y12.log"))
        check("Y gain 1.2 reduced correctly", "Y effective_gain=1.2000" in r.stdout
              and "suggested_permille=438" in r.stdout, r.stdout)
        check("Y gain leaves X untouched", "X effective_gain=1.0000" in r.stdout
              and "suggested_permille=575" in r.stdout, r.stdout)

        # Offset only (+0.10 u on Y, slope perfect): flagged, not folded
        # into gain, scale unchanged.
        make_log(d / "offset.log", lambda x, y: (400 * x, 200 * y + 20))
        r = run("--edge-x", "400", "--edge-y", "200", str(d / "offset.log"))
        check("offset flagged", "Y OFFSET FLAGGED" in r.stdout, r.stdout)
        check("offset not folded into gain", "Y effective_gain=1.0000" in r.stdout
              and "suggested_permille=525" in r.stdout, r.stdout)

        # No anchor: guest conversion reported, no scale named.
        r = run(str(d / "y12.log"))
        check("no anchor refuses scale", "no edge anchor" in r.stdout
              and "suggested_permille" not in r.stdout, r.stdout)

        # Clamped guest, gain 1.5 on X pinned at +-400, plus out-of-view
        # samples: plateaus excluded, edge inferred from both extremes,
        # 575/1.5 = 383. Y perfect with its own argument anchor.
        clamp = lambda v, e: max(-e, min(e, v))
        make_log(d / "clamp.log", lambda x, y: (clamp(600 * x, 400), 200 * y),
                 us=[i / 20 for i in range(-20, 21)],
                 extra=[(1.3, 0.0), (-1.3, 0.0)])
        r = run("--edge-y", "200", str(d / "clamp.log"))
        check("clamp plateau excluded and counted",
              "clamped_plateau=0" not in r.stdout.split("Y log")[0], r.stdout)
        check("out of view excluded and counted", "out_of_view=2" in r.stdout, r.stdout)
        check("clamped X gain and scale", "X effective_gain=1.5000" in r.stdout
              and "suggested_permille=383" in r.stdout
              and "edge_source=clamped-plateaus" in r.stdout, r.stdout)

        # Displayed holds, no game units: X perfect, Y gain 0.8 (pointer
        # falls short, scale must grow 525/0.8 = 656).
        holds = []
        for i in range(-4, 5):
            u = i / 5
            holds.append(f"x {u:.3f} {u:.3f}")
            holds.append(f"y {u:.3f} {0.8 * u:.3f}")
        (d / "holds.txt").write_text("\n".join(holds) + "\n")
        r = run("--holds", str(d / "holds.txt"))
        check("holds Y shortfall grows scale", "Y effective_gain=0.8000" in r.stdout
              and "suggested_permille=656" in r.stdout, r.stdout)
        check("holds X untouched", "X effective_gain=1.0000" in r.stdout
              and "suggested_permille=575" in r.stdout, r.stdout)

        # 4:3 boot: unscaled, hypothetical factor only.
        make_log(d / "43.log", lambda x, y: (300 * x, 200 * y),
                 aspect=0, wide=0)
        r = run("--edge-x", "300", "--edge-y", "200", str(d / "43.log"))
        check("4:3 unscaled hypothetical", "current_permille=1000" in r.stdout
              and "hypothetical" in r.stdout, r.stdout)
    print(f"\n{sum(CHECKS)}/{len(CHECKS)} checks passed")
    return 0 if all(CHECKS) else 1


if __name__ == "__main__":
    sys.exit(main())
