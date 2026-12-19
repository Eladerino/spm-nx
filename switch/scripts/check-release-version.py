#!/usr/bin/env python3
# Pre-upload check for a Switch release: the tag, the zip's name and the version baked into
# the NRO must all agree with SPM_VERSION in switch/cmake/SpmSwitch.cmake.
#
# Why it exists: the in-game updater compares the baked version with the newest release tag.
# If a release goes out tagged v0.5.6 while the NRO inside still says 0.5.5, every check finds
# the release newer, installs it, restarts into 0.5.5 and finds it newer again, forever. The
# updater also only downloads the asset named spm-nx-{tag}.zip (updater_horizon.cpp), so a
# zip under any other name is invisible to it.
#
# Usage: check-release-version.py --tag v0.5.6 [--zip path/to/spm-nx-v0.5.6.zip]
# Without --zip only the tag and SpmSwitch.cmake are compared. With it, the zip's name and
# the NACP version inside switch/spm-nx/spm-nx.nro are checked too.
# Exit: 0 = all agree, 1 = a mismatch, 2 = the check could not run.
import argparse
import pathlib
import re
import struct
import sys
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
CMAKE = ROOT / "switch" / "cmake" / "SpmSwitch.cmake"
NRO_IN_ZIP = "switch/spm-nx/spm-nx.nro"
NACP_DISPLAY_VERSION = 0x3060  # NACP field offset, 0x10 bytes, NUL padded


def cmake_version():
    found = re.findall(r'^\s*set\(SPM_VERSION "([^"]+)"\)', CMAKE.read_text(), re.MULTILINE)
    if len(found) != 1:
        raise ValueError(f"expected one set(SPM_VERSION ...) in {CMAKE}, found {len(found)}")
    return found[0]


def nro_version(nro):
    # The NRO header sits at 0x10 ("NRO0"); its total image size at 0x18 is where the asset
    # section starts. The asset header lists the NACP as an (offset, size) pair relative to it.
    if len(nro) < 0x20 or nro[0x10:0x14] != b"NRO0":
        raise ValueError("not an NRO (no NRO0 magic)")
    aset = struct.unpack_from("<I", nro, 0x18)[0]
    if nro[aset:aset + 4] != b"ASET":
        raise ValueError("the NRO has no asset section, so no NACP")
    nacp_off, nacp_size = struct.unpack_from("<QQ", nro, aset + 0x18)
    nacp = nro[aset + nacp_off:aset + nacp_off + nacp_size]
    if len(nacp) < NACP_DISPLAY_VERSION + 0x10:
        raise ValueError("the NACP is too short")
    return nacp[NACP_DISPLAY_VERSION:NACP_DISPLAY_VERSION + 0x10].split(b"\0", 1)[0].decode("utf-8")


def main():
    ap = argparse.ArgumentParser(description="Switch release version check (see header).")
    ap.add_argument("--tag", required=True, help="the release tag, for example v0.5.6")
    ap.add_argument("--zip", help="the release zip to upload")
    args = ap.parse_args()

    try:
        version = cmake_version()
    except (OSError, ValueError) as e:
        print(f"RELEASE CHECK COULD NOT RUN: {e}", file=sys.stderr)
        return 2

    problems = []
    if args.tag != "v" + version:
        problems.append(f"tag {args.tag} does not match SPM_VERSION {version} (expected v{version})")

    if args.zip:
        zpath = pathlib.Path(args.zip)
        if zpath.name != f"spm-nx-{args.tag}.zip":
            problems.append(f"zip is named {zpath.name}; the updater only downloads spm-nx-{args.tag}.zip")
        try:
            with zipfile.ZipFile(zpath) as z:
                baked = nro_version(z.read(NRO_IN_ZIP))
        except (OSError, KeyError, ValueError, zipfile.BadZipFile, struct.error, UnicodeDecodeError) as e:
            print(f"RELEASE CHECK COULD NOT RUN: reading {NRO_IN_ZIP} from {zpath}: {e}", file=sys.stderr)
            return 2
        if baked != version:
            problems.append(f"the NRO in the zip says {baked}, SPM_VERSION says {version}: "
                            "rebuild before uploading")

    for p in problems:
        print(f"[release-check] FAIL: {p}", file=sys.stderr)
    if problems:
        return 1
    print(f"[release-check] OK: {args.tag} matches SPM_VERSION {version}"
          + (" and the NRO in the zip" if args.zip else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
