"""tools/wide-survey.py from a clean checkout, with a stand-in for the game (Linux or macOS; no disc, no build)."""
import importlib.util
import os
import shutil
import stat
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
GAME = '''#!{python}
import os, sys, time
from pathlib import Path
logs = Path('UserData/Logs') / f'now_pid{{os.getpid()}}'
logs.mkdir(parents=True)
log = (logs / 'console.log').open('w')
def say(text):
    log.write(text + '\\n'); log.flush()
    print(text, file=sys.stderr, flush=True)
config = Path('UserData/Config.toml').read_text()
assert 'muted = true' in config and 'dvd_root' in config and 'Disc' in config, config
assert Path('wii_bootstrap').is_dir() and Path('dsp_coef.bin').is_file()
assert os.environ['SPM_WIDE_LOG'] == '1' and 'SPM_CULL_TEST' not in os.environ
wide = 'window_width = 1560' in config
if 'SPM_MAP_SWEEP_FILE' in os.environ:
    for name in Path(os.environ['SPM_MAP_SWEEP_FILE']).read_text().split():
        say(f'[runtime] [spmsweep] attempt {{name}}')
        say(f'[wide] map {{name}}')
        say('[wide] 3D camera 1333 0 608 0 x1.000 (view x1.000)')
        if name == 'he1_01': say('[wide] 4:3 sized -75 -100 75 100 x1.000 (view x1.000)')
        say(f'[runtime] [spmsweep] sampled {{name}} frames=180')
    time.sleep(30)
else:
    new = not Path('start_map.txt').exists()
    assert new != Path('UserData/Saves/save').exists(), 'a new game has no save, a warp has one'
    name, gsw0, *door = ['aa1_01', '0'] if new else Path('start_map.txt').read_text().split()
    say('[scene] frame 5 seq 1 map - ctrl -1 keyoff -1 message 0 flags 00000000 cameras ................')
    say(f'[scene] frame 90 seq 2 map {{name}} ctrl 0 keyoff 1 message 0 flags 00000000 cameras 3...............')
    say(f'[actor] {{name}} 2D pose 7 at 0.81 (3.20 if the matrix is in camera space) control 0 moved '
        + ('0.40' if 'SPM_WINGS' in os.environ else '0.00'))
    say(f'[wide] door {{"".join(door) or "none"}} 1 2 3 4 x{{0.821 if wide else 1:.3f}} (view x1.000)')
    say(f'[wide] in {{os.getcwd()}} 1 2 3 4 x1.000 (view x1.000)')
    time.sleep(30)
'''


def main():
    if os.name == 'nt':
        print('wide_survey: skipped, the stand-in game is a script')
        return 0
    os.environ['SPM_CULL_TEST'] = '1'  # a leftover that must not reach the game
    with tempfile.TemporaryDirectory() as temp:
        old, new = Path(temp) / 'old', Path(temp) / 'new'
        for name in ('Disc/DATA/sys', 'Disc/DATA/files/map', 'game', 'toolchain/llvm-mingw/bin', 'toolchain/CMake/bin', 'toolchain/Ninja',
                     'wiicompiled/Dependencies/dawn_prebuilt/bin', 'wiicompiled/translator/src/Translator.Cli/bin/Release/net8.0',
                     'Play/UserData/Saves'):
            (old / name).mkdir(parents=True)
        for name in ('Disc/DATA/sys/boot.bin', 'game/main.dol', 'game/spm_linked.rel', 'game/spm_rel_layout.json', 'Play/UserData/Saves/save',
                     'Disc/DATA/files/map/he1_01.bin', 'Disc/DATA/files/map/mac_01.bin', 'toolchain/llvm-mingw/bin/x86_64-w64-mingw32-clang++.exe',
                     'toolchain/CMake/bin/cmake.exe', 'toolchain/Ninja/ninja.exe', 'wiicompiled/Dependencies/dawn_prebuilt/bin/webgpu_dawn.dll',
                     'wiicompiled/translator/src/Translator.Cli/bin/Release/net8.0/Translator.Cli.dll'):
            (old / name).write_text('x')
        shutil.copytree(REPO / 'tools', new / 'tools', ignore=shutil.ignore_patterns('__pycache__'))
        (new / 'wiicompiled/translator/src/Translator.Cli').mkdir(parents=True)

        spec = importlib.util.spec_from_file_location('survey', new / 'tools/wide-survey.py')
        survey = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(survey)
        survey.FREE_GB = 0

        def run(*argv):
            sys.argv = ['wide-survey.py', *map(str, argv)]
            return survey.main()

        assert run('check') == 1, 'an empty tree is not ready'
        assert not run('setup', '--from', old), 'setup finds everything'
        assert (new / 'Play/UserData/Saves/save').is_file()
        assert run('check') == 1, 'not built yet'

        build = new / 'wiicompiled/native-build'  # what the build leaves behind
        (build / 'wii_bootstrap').mkdir(parents=True)
        (build / 'webgpu_dawn.dll').write_text('x')
        (build / 'dsp_coef.bin').write_text('x')
        (new / 'Play/engine_usa.dll').write_text('x')
        exe = new / 'Play/SuperPaperMario.exe'
        exe.write_text(GAME.format(python=sys.executable))
        exe.chmod(exe.stat().st_mode | stat.S_IXUSR)
        shards = new / 'wiicompiled/generated/build_shards/base_common'
        shards.mkdir(parents=True)
        shard = shards / 'a.cpp'
        shard.write_text('extern "C" void func_800496B0(CpuContext* MKW_RESTRICT ctx)\n{\n    goto L_800496B0;\n}\n')
        subprocess.run([sys.executable, REPO / 'switch/scripts/patch-stage-wings.py', new / 'wiicompiled/generated'], check=True, stdout=subprocess.DEVNULL)
        assert run('check') == 0

        survey.SCENES = [(*s[:4], 3, s[5]) for s in survey.SCENES]
        assert run('run', '--windows', 8) == 0
        out = next((new / 'autotest').iterdir())
        text = ''.join(p.read_text() for p in sorted(out.glob('send-back-*.txt')))
        for wanted in ('stage wings hooked: yes', '## new-game-16x9: aa1_01, new game', '## chapter-start-phone-wings: he1_01, story 11, door doa1_l',
                       'reached he1_03: yes', 'moved 0.40 to 0.40', 'x0.821', '[wide] door doa1_l', '2/2 maps',
                       'he1_01: -0.75 to 0.75 across, -1.00 to 1.00 up', '4:3 3D camera over the whole screen, 2 maps: he1_01 mac_01'):
            assert wanted in text, f'{wanted!r} not in:\n{text}'
        assert text.count('reached') == 12 and 'reached aa1_01: no' not in text and 'FAILED' not in text, text
        assert temp not in text, 'no folder of this PC in what is sent back'
        assert (old / 'Disc/DATA/sys/boot.bin').is_file()
    print('wide_survey: setup, check and a whole run from a clean checkout, 0 failed')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
