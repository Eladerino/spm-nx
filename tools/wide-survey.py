#!/usr/bin/env python3
"""The whole check for what the game leaves at the sides of a wide picture, on a PC, in one go.

    python tools/wide-survey.py setup --from C:\\path\\to\\the\\spm\\tree    links the disc, tools and saves of a tree that builds
    powershell -ExecutionPolicy Bypass -File tools\\build-spm.ps1
    python tools/wide-survey.py check                                       says what is missing, runs nothing
    python tools/wide-survey.py run                                         five scenes, then every map
    python tools/wide-survey.py run --only scenes                           (or --only maps)

Everything runs on private copies of the game folder and saves, off screen and muted. `setup` only links and copies
into this tree; it changes nothing in the other one and downloads nothing. The answers land in
autotest/wide-survey-<time>/send-back-*.txt: log lines and numbers, no pictures and no game data. The pictures stay
in the same folder's shots.

Scenes: a new game from its first scene (Mario's house), the start of chapter 1-1, both staged for the game's own
picture, and an ordinary door and pipe to compare them with. Each runs at 16:9 and at a 19.5:9 phone's shape; the
story ones again with SPM_WINGS=1, which keeps waiting actors past the edge. --scenes new-game runs only that one.
"""
import argparse
import collections
import datetime
import importlib.util
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FREE_GB = 30
WINDOWS = {'16x9': '1280x720', 'phone': '1560x720'}
# name, map, story value (None: a new game, no warp), door, seconds, a story scene
SCENES = [
    ('new-game', 'aa1_01', None, '', 300, True),
    ('chapter-start', 'he1_01', 11, 'doa1_l', 200, True),
    ('door', 'he1_02', 20, 'doa1_l', 100, False),
    ('pipe', 'he1_03', 20, 'dokan_1', 100, False),
]
LINKS = ['Disc', 'game', 'toolchain', 'wiicompiled/Dependencies', 'wiicompiled/translator/src/Translator.Cli/bin']
NEEDED = ['Disc/DATA/sys/boot.bin', 'Disc/DATA/files/map', 'game/main.dol', 'game/spm_linked.rel', 'game/spm_rel_layout.json',
          'wiicompiled/translator/src/Translator.Cli/bin/Release/net8.0/Translator.Cli.dll']
TOOLS = ['toolchain/llvm-mingw/bin/x86_64-w64-mingw32-clang++.exe', 'toolchain/CMake/bin/cmake.exe', 'toolchain/Ninja/ninja.exe',
         'wiicompiled/Dependencies/dawn_prebuilt/bin/webgpu_dawn.dll']
CONFIG = '''[video]
widescreen = true
force_16_9 = false
skip_unready_pipelines = true
disable_copy_filter = true
show_fps = false
display_mode = "windowed"
window_width = 1280
window_height = 720
aspect_mode = 2

[audio]
muted = true

[paths]
dvd_root = '{disc}'
'''
ACTOR = re.compile(r'\[actor\] (.*?) pose (\d+) at (-?[\d.]+) \((-?[\d.]+) if .*?\) control (\d) moved (-?[\d.]+)')


def free_gb():
    return shutil.disk_usage(ROOT).free / 2**30


def missing():
    """What the build or the run would stop on, as sentences."""
    out = [f'{p} is missing' for p in NEEDED if not (ROOT / p).exists()]
    out += [f'{p} is missing (build-spm.ps1 would download it: ask first)' for p in TOOLS if not (ROOT / p).exists()]
    if free_gb() < FREE_GB:
        out.append(f'only {free_gb():.0f} GB free, under the {FREE_GB} GB limit')
    return out


def link(target, source):
    target.parent.mkdir(parents=True, exist_ok=True)
    if os.name == 'nt':  # a junction needs no administrator rights
        subprocess.run(['cmd', '/c', 'mklink', '/J', str(target), str(source)], check=True, stdout=subprocess.DEVNULL)
    else:
        target.symlink_to(source, target_is_directory=True)


def setup(source):
    source = source.resolve()
    if source == ROOT or not (source / 'wiicompiled').is_dir():
        raise SystemExit(f'{source} is not another SPM tree')
    for name in LINKS:
        if (ROOT / name).exists():
            print(f'kept    {name}')
        elif (source / name).is_dir():
            link(ROOT / name, source / name)
            print(f'linked  {name}')
        else:
            print(f'absent  {name} (the other tree has none)')
    for name in ('Saves', 'NAND', 'button_icons'):
        a, b = source / 'Play/UserData' / name, ROOT / 'Play/UserData' / name
        if a.is_dir() and not b.exists():
            shutil.copytree(a, b)
            print(f'copied  Play/UserData/{name}')
    problems = missing()
    print('\n'.join(problems) if problems else 'ready to build: tools\\build-spm.ps1')
    return bool(problems)


def stage_play():
    """Play as the sweeps expect it. build-spm.ps1 copies only the engine there; the rest sits beside the build."""
    play, build = ROOT / 'Play', ROOT / 'wiicompiled/native-build'
    play.mkdir(exist_ok=True)
    for file in [*build.glob('*.dll'), *(build / n for n in ('dsp_coef.bin', 'cacert.pem', 'initial_pipeline_cache.db'))]:
        if file.is_file() and not (play / file.name).exists():
            shutil.copy2(file, play / file.name)
    if not (play / 'wii_bootstrap').is_dir() and (build / 'wii_bootstrap').is_dir():
        shutil.copytree(build / 'wii_bootstrap', play / 'wii_bootstrap')
    config = play / 'UserData/Config.toml'
    if not config.is_file():
        config.parent.mkdir(parents=True, exist_ok=True)
        config.write_text(CONFIG.format(disc=ROOT / 'Disc/DATA'), encoding='utf-8')
    return [f'Play/{p} is missing: build first (tools\\build-spm.ps1)' for p in
            ('SuperPaperMario.exe', 'engine_usa.dll', 'webgpu_dawn.dll', 'dsp_coef.bin', 'wii_bootstrap') if not (play / p).exists()]


def commit():
    try:
        return subprocess.check_output(['git', '-C', str(ROOT), 'rev-parse', 'HEAD'], text=True, stderr=subprocess.DEVNULL).strip()
    except (OSError, subprocess.CalledProcessError):
        return 'unknown'


def hooked():
    shards = ROOT / 'wiicompiled/generated/build_shards/base_common'
    return any('SpmStageActor spmStageActor(ctx);' in p.read_text(encoding='utf-8', errors='replace') for p in shards.glob('*.cpp'))


def scene_report(folder, map_name):
    """One scene's [scene], [actor] and [wide] lines, without repeats."""
    logs = [p for p in (folder / 'run.log', *folder.rglob('console.log')) if p.is_file()]
    lines = max((p.read_text(encoding='utf-8', errors='replace').splitlines() for p in logs), default=[],
                key=lambda ls: sum(l.startswith(('[scene]', '[actor]', '[wide]')) for l in ls))
    scene = [l for l in lines if l.startswith('[scene]')]
    first = next((i for i, l in enumerate(scene) if f'map {map_name} ' in l), None)
    out = [f'reached {map_name}: {"no" if first is None else "yes"}; {len(lines)} log lines']
    kept = scene[first:] if first is not None else scene
    out += kept[:120] + ([f'... {len(kept) - 120} more [scene] lines'] if len(kept) > 120 else [])
    actors = collections.OrderedDict()
    for found in filter(None, map(ACTOR.search, lines)):
        place, pose, x, eye, control, moved = found.groups()
        actors.setdefault((place, pose), []).append((float(x), float(eye), control, float(moved)))
    for (place, pose), seen in list(actors.items())[:60]:
        xs, eyes, moves = [s[0] for s in seen], [s[1] for s in seen], [s[3] for s in seen]
        out.append(f'[actor] {place} pose {pose}: {len(seen)} spots, at {xs[0]:.2f} first, {min(xs):.2f} to {max(xs):.2f} '
                   f'(camera space {eyes[0]:.2f} first, {min(eyes):.2f} to {max(eyes):.2f}), control {"/".join(sorted({s[2] for s in seen}))}, '
                   f'moved {min(moves):.2f} to {max(moves):.2f}')
    raw = [l for l in lines if l.startswith('[actor]')]  # who does what in which order
    out += ['in order:'] + raw[:60] + ([f'... {len(raw) - 60} more [actor] lines'] if len(raw) > 60 else []) if raw else []
    if len(actors) > 60:
        out.append(f'... {len(actors) - 60} more actors')
    wide = list(collections.OrderedDict.fromkeys(l for l in lines if l.startswith('[wide]')))
    out += wide[:80] + ([f'... {len(wide) - 80} more [wide] lines'] if len(wide) > 80 else [])
    bad = [l for l in lines if re.search(r'\[fatal\]|assertion failed|OS::Panic', l, re.I)]
    return '\n'.join(out + bad[:10])


def survey_env(window, wings=False):
    env = os.environ.copy()
    for name in [n for n in env if n.startswith('SPM_')]:
        del env[name]  # a switch left over from another test must not change this one
    env.update(SPM_WIDE_LOG='1', SPM_SWEEP_WINDOW=window)
    if wings:
        env['SPM_WINGS'] = '1'
    return env


def scenes(out, windows, only=None):
    runs = [(f'{name}-{shape}{"-wings" if wings else ""}', map_name, gsw0, door, seconds, size, wings)
            for shape, size in WINDOWS.items() for name, map_name, gsw0, door, seconds, story in SCENES
            if not only or name in only.split(',')
            for wings in ([False, True] if story else [False])]
    presses = ','.join(f'{ms}:TWO:100' for ms in range(1000, 320000, 2000)) + ',5000:PLUS:100'
    waiting, running, parts = list(runs), [], {}
    while waiting or running:
        while waiting and len(running) < windows:
            run = waiting.pop(0)
            name, map_name, gsw0, door, seconds, size, wings = run
            start = ['--new-game'] if gsw0 is None else ['--map', map_name, '--gsw0', str(gsw0)]
            cmd = [sys.executable, str(ROOT / 'tools/play-script.py'), *start, '--input', presses,
                   '--seconds', str(seconds), '--shots', ','.join(map(str, range(30, seconds, 3))), '--out', str(out / 'scenes' / name)]
            if door:
                cmd += ['--door', door]
            (out / 'scenes').mkdir(exist_ok=True)
            log = (out / 'scenes' / f'{name}.txt').open('w')
            running.append((run, subprocess.Popen(cmd, cwd=ROOT, env=survey_env(size, wings), stdout=log, stderr=subprocess.STDOUT)))
            print(f'started {name}', flush=True)
        run, process = running.pop(0)
        code = process.wait()
        name, map_name, gsw0, door, seconds, size, wings = run
        text = scene_report(out / 'scenes' / name, map_name)
        if code:
            text += '\nFAILED: ' + (out / 'scenes' / f'{name}.txt').read_text(errors='replace').strip()[-600:]
        parts[name] = f'## {name}: {map_name}, {"new game" if gsw0 is None else f"story {gsw0}"}, door {door or "none"}, {size}\n{text}'
        print(f'done    {name}: {text.splitlines()[0]}', flush=True)
    return [parts[run[0]] for run in runs]


def maps(out, windows, only):
    spec = importlib.util.spec_from_file_location('wide_report', ROOT / 'tools/wide-report.py')
    reporter = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(reporter)
    parts = []
    for shape, size in WINDOWS.items():
        if free_gb() < FREE_GB:
            parts.append(f'## every map, {size}\nskipped: only {free_gb():.0f} GB free')
            continue
        folder = out / f'maps-{shape}'
        env = survey_env(size)
        env['SPM_SWEEP_GSW0_TABLE'] = str(ROOT / 'tools/sweep-gsw0.txt')
        cmd = [sys.executable, str(ROOT / 'tools/sweep-parallel.py'), '--out', str(folder), '--windows', str(windows)]
        if only:
            cmd += ['--maps', only]
        print(f'every map at {size}', flush=True)
        code = subprocess.run(cmd, cwd=ROOT, env=env).returncode
        report = folder / 'REPORT.md'
        head = report.read_text(encoding='utf-8').splitlines()[0] if report.is_file() else f'no report, exit {code}'
        parts.append(f'## every map, {size}\n{head}\n{reporter.report(folder)}')
    return parts


def send_back(out, parts):
    """Sheet cells hold 50,000 characters, so the text is cut into files that fit one. No folder of this PC is named."""
    head = f'# Wide picture survey\ncommit {commit()}\nstage wings hooked: {"yes" if hooked() else "NO"}'
    pages, page = [], head
    for part in parts:
        for chunk in [part[i:i + 40000] for i in range(0, len(part), 40000)]:
            if len(page) + len(chunk) > 42000:
                pages.append(page)
                page = head.splitlines()[0]
            page += '\n\n' + chunk
    pages.append(page)
    for i, page in enumerate(pages, 1):
        for path in (str(ROOT), str(Path.home())):
            page = page.replace(path, '...').replace(path.replace('\\', '/'), '...')
        (out / f'send-back-{i}.txt').write_text(page + '\n', encoding='utf-8')
    print(f'\nSend back: {len(pages)} file(s), {out / "send-back-1.txt"}' + (' and on' if len(pages) > 1 else ''))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('step', choices=['setup', 'check', 'run'])
    ap.add_argument('--from', dest='source', type=Path, help='setup: a tree that already builds the PC or Switch version')
    ap.add_argument('--only', choices=['scenes', 'maps'])
    ap.add_argument('--scenes', help='run: these scenes only, comma-separated; maps are left out')
    ap.add_argument('--maps', help='run: these maps only, comma-separated (a quick try)')
    ap.add_argument('--windows', type=int, default=3, help='run: how many copies of the game at once')
    args = ap.parse_args()
    if args.step == 'setup':
        if not args.source:
            ap.error('setup needs --from')
        return setup(args.source)
    problems = [p for p in missing() if not p.startswith(('toolchain', 'wiicompiled/Dep'))] + stage_play()
    if problems:
        print('\n'.join(problems))
        return 1
    print(f'commit {commit()}\nstage wings hooked: {"yes" if hooked() else "NO"}\n{free_gb():.0f} GB free')
    if args.step == 'check':
        return 0
    out = ROOT / 'autotest' / f'wide-survey-{datetime.datetime.now():%Y%m%d-%H%M%S}'
    out.mkdir(parents=True)
    parts = []
    try:
        if args.only != 'maps':
            parts += scenes(out, max(1, args.windows), args.scenes)
        if args.only != 'scenes' and not args.scenes:
            parts += maps(out, max(1, args.windows), args.maps)
    finally:  # whatever finished is worth sending
        send_back(out, parts)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
