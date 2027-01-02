#!/usr/bin/env python3
"""Content-addressed Android build stages; logs and proprietary outputs stay ignored."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
WC = ROOT / 'wiicompiled'
STATE = ROOT / 'build-logs/android'
ORIGINAL = '0d7487bc387ee1e905be335acc1e25300eb28bb8949667f753f038dbd9cf53b3'
PATCHED = 'cd3b5662f61369d5ff946098033be69de8084a20b0dfd3c3d4f4819eed6d21ac'
# The Switch build's fixes to its copy of the translated code, in its order (switch/scripts/build-switch.sh
# says what each does). Each one stops the build if the code it expects is not there.
PATCHES = [ROOT / 'switch/scripts' / f'patch-{name}.py' for name in ('anim-draw', 'npc-guard', 'bboxcache', 'sqrt', 'hitindex', 'stage-wings', 'tippi-edge', 'omni')]
DAWN = '0e63e8cbf53551f703f582d1306f4257c0380353f66b53369d96952ce6d9f934'


def digest(path):
    h = hashlib.sha256()
    with Path(path).open('rb') as f:
        for block in iter(lambda: f.read(1024 * 1024), b''):
            h.update(block)
    return h.hexdigest()


def tree(*paths):
    out = {}
    for path in paths:
        path = Path(path)
        candidates = sorted(path.rglob('*')) if path.is_dir() else [path]
        for p in candidates:
            if p.is_file() and not any(x in ('bin', 'obj', '__pycache__') for x in (p.relative_to(path).parts if path.is_dir() else ())):
                out[str(p)] = digest(p)
    return out


def run(argv, log, cwd=ROOT):
    subprocess.run([str(x) for x in argv], cwd=cwd, stdout=log,
                   stderr=subprocess.STDOUT, check=True)


def stage(name, inputs, action, outputs):
    """Rehash inputs AND successful outputs; a missing/corrupt output invalidates the stage."""
    STATE.mkdir(parents=True, exist_ok=True)
    key = hashlib.sha256(json.dumps(inputs, sort_keys=True).encode()).hexdigest()
    record = STATE / (name + '.json')
    if record.exists():
        old = json.loads(record.read_text())
        if old['key'] == key and all(Path(p).is_file() and digest(p) == h
                                    for p, h in old['outputs'].items()):
            print(f'PASS {name} cached: {record}', flush=True)
            return
    logfile = STATE / (name + '.log')
    try:
        with logfile.open('w') as log:
            action(log)
        artifacts = outputs() if callable(outputs) else outputs
        if not artifacts:
            raise RuntimeError('stage produced no artifacts')
        hashes = {str(p): digest(p) for p in artifacts}
        record.write_text(json.dumps({'key': key, 'inputs': inputs, 'outputs': hashes}, indent=2) + '\n')
        print(f'PASS {name}: {record}', flush=True)
    except Exception as e:
        lines = logfile.read_text(errors='replace').splitlines()
        useful = next((x for x in lines if any(s in x.lower() for s in ('error:', 'error ', 'fatal', 'exception'))), str(e))
        print(f'FAIL {name}: {useful}\nlog: {logfile}', file=sys.stderr)
        print('\n'.join(lines[-8:]), file=sys.stderr)
        raise SystemExit(1)


def clang_major(ndk):
    clang = next((ndk / 'toolchains/llvm/prebuilt').glob('*/bin/clang'))
    return subprocess.check_output([str(clang), '--version'], text=True).split('clang version ')[1].split('.')[0]


def write_capture_manifest(ndk):
    """What the recording build is, in build-switch.sh's own manifest format, for the folder its files go into."""
    out = STATE / 'pgo-capture'
    out.mkdir(parents=True, exist_ok=True)
    git = lambda *a: subprocess.run(['git', '-C', str(ROOT), *a], capture_output=True, text=True).stdout.strip()
    (out / 'manifest.txt').write_text(
        '# SPM profile manifest, written by tools/android/pipeline.py --pgo-capture; --pgo checks it.\n'
        f'region=R8PE01-USA\ncommit={git("rev-parse", "HEAD")}\ntree_dirty={int(bool(git("status", "--porcelain")))}\n'
        f'clang_major={clang_major(ndk)}\nscope=game+runtime+aurora\nplatform=android\n'
        f'shards_fingerprint={digest(WC / "generated/build_shards/shards.cmake")}\n')
    print(f'recording build: package it with TEST=1 tools/android/app-deploy.sh, so it sits beside the real app. After '
          f'the session, copy the phone\'s Android/data/com.wiicompiled.spm.test/files/pgo/'
          f'spm-*.profraw into {out}, then build with --pgo {out}', flush=True)


def merge_profile(folder, ndk):
    """The profile to build with, merged by the NDK's own llvm-profdata, once its manifest says it fits here."""
    manifest = folder / 'manifest.txt'
    if not manifest.is_file():
        raise SystemExit(f'--pgo: no manifest.txt in {folder}: a profile of unknown origin is not used')
    said = dict(line.split('=', 1) for line in manifest.read_text().splitlines() if '=' in line and not line.startswith('#'))
    tools = next((ndk / 'toolchains/llvm/prebuilt').glob('*/bin'))
    major = clang_major(ndk)
    if said.get('region') != 'R8PE01-USA' or 'game+runtime' not in said.get('scope', ''):
        raise SystemExit(f'--pgo: that profile is for {said.get("region")}, {said.get("scope")}, not the whole USA game')
    if said.get('clang_major') != major:
        raise SystemExit(f'--pgo: recorded with clang {said.get("clang_major")}, and this NDK has clang {major}')
    raws = sorted(folder.glob('*.profraw')) or [folder / 'spm.profdata']
    if not raws[0].is_file():
        raise SystemExit(f'--pgo: no .profraw files or spm.profdata in {folder}')
    out = STATE / 'pgo'
    out.mkdir(parents=True, exist_ok=True)
    fresh = out / 'spm.new.profdata'
    subprocess.run([str(tools / 'llvm-profdata'), 'merge', '-o', str(fresh), *map(str, raws)], check=True)
    profile = out / 'spm.profdata'
    if not profile.is_file() or digest(profile) != digest(fresh):
        shutil.copyfile(fresh, profile)  # (left alone when it is the same, so nothing reconfigures)
    (out / 'profdata-show.txt').write_text(subprocess.check_output([str(tools / 'llvm-profdata'), 'show', str(profile)], text=True))
    print(f'profile: {len(raws)} file(s), trained on {said.get("commit", "?")[:12]}, clang {major}', flush=True)
    return profile


def build_and_check(build, target, jobs, profile, log):
    run(['cmake', '--build', build, '--target', target, '--parallel', jobs], log)
    if not profile:
        return
    # How much of the profile still fits. Every file the profile covers was compiled in this run when
    # the profile is new; a later run that compiled only a few files can only speak for those.
    log.flush()
    compiled = Path(log.name).read_text(errors='replace')
    print(f'profile fit, over the {compiled.count("Building CXX object")} files compiled this time:', flush=True)
    subprocess.run([sys.executable, str(ROOT / 'switch/scripts/pgo-fit-check.py'), '--log', log.name,
                    '--show', str(STATE / 'pgo/profdata-show.txt')], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('stage', choices=['prepare-inputs', 'translator', 'translate', 'configure', 'build', 'verify', 'all'])
    parser.add_argument('--disc', type=Path, default=ROOT / 'resources/Super Paper Mario [R8PE01].wbfs')
    parser.add_argument('--dotnet', type=Path, default=ROOT / 'toolchain/dotnet/dotnet')
    parser.add_argument('--ndk', type=Path, default=os.environ.get('ANDROID_NDK_ROOT'), required='ANDROID_NDK_ROOT' not in os.environ)
    parser.add_argument('--dawn', type=Path, default=os.environ.get('DAWN_ANDROID_ARCHIVE'),
                        help='local dawn-android-aarch64.tar.gz; Aurora downloads its pinned build otherwise')
    parser.add_argument('--core', action='store_true', help='Build/verify the libretro target instead of the standalone runtime')
    parser.add_argument('--jobs', type=int, default=4)
    parser.add_argument('--pgo', type=Path, help='folder with a capture build\'s manifest.txt (Android\'s or the Switch\'s) '
                        'and its .profraw files or merged spm.profdata: build the app with that profile')
    parser.add_argument('--pgo-capture', action='store_true', help='build the slow app that records a profile as it is played')
    parser.add_argument('--arch', default='armv8-a', help='ISA floor: armv8-a, or armv8.2-a for devices that have it')
    args = parser.parse_args()
    os.environ.update(DOTNET_CLI_TELEMETRY_OPTOUT='1', DOTNET_CLI_HOME=str(ROOT / 'toolchain/dotnet-home'))
    scripts = tree(Path(__file__), ROOT / 'tools/extract_wbfs.py', WC / 'projects/spm/tools/prelink_spm_rel.py')
    game = ROOT / 'game'
    disc = ROOT / 'Disc/DATA'
    project = game / 'android-stock.yml'
    translator = WC / 'translator/src/Translator.Cli/bin/Release/net8.0/Translator.Cli.dll'
    # The libretro core, the standalone app and each ISA build in separate trees.
    suffix = '' if args.arch == 'armv8-a' else '-' + args.arch.replace('.', '')
    build = WC / (('native-build/android' if args.core else 'native-build/android-app') + suffix)
    configure_stage = ('configure' if args.core else 'configure-app') + suffix
    selected = lambda s: args.stage in (s, 'all')
    if (args.pgo or args.pgo_capture) and args.core:
        raise SystemExit('--pgo and --pgo-capture are for the standalone app')
    if args.pgo and args.pgo_capture:
        raise SystemExit('--pgo-capture records a profile and --pgo uses one: pick one')
    profile = merge_profile(args.pgo, args.ndk) if args.pgo and (selected('configure') or selected('build')) else None
    if selected('prepare-inputs'):
        def prepare(log):
            # Reuse a complete extraction only when its own content manifest matches this disc.
            extract_record = STATE / 'extract.json'
            source_hash = digest(args.disc)
            extracted = tree(disc) if disc.exists() else {}
            cached = json.loads(extract_record.read_text()) if extract_record.exists() else {}
            if cached.get('source') != source_hash or cached.get('files') != extracted:
                disc.parent.mkdir(exist_ok=True)
                # An existing disc tree is never adopted or overwritten.
                with tempfile.TemporaryDirectory(prefix='android-extract-', dir=disc.parent) as temp:
                    fresh = Path(temp) / 'DATA'
                    run([sys.executable, ROOT / 'tools/extract_wbfs.py', args.disc, fresh], log)
                    if (fresh / 'sys/boot.bin').read_bytes()[:8] != b'R8PE01\x00\x00':
                        raise RuntimeError('requires R8PE01 revision 0')
                    fresh_hashes = {str(Path(p).relative_to(fresh)): h for p, h in tree(fresh).items()}
                    old_hashes = {str(Path(p).relative_to(disc)): h for p, h in extracted.items()}
                    if disc.exists():
                        if fresh_hashes != old_hashes:
                            raise RuntimeError('existing Disc/DATA differs from this disc; preserve it and choose a clean workspace')
                    else:
                        shutil.move(str(fresh), str(disc))
                extract_record.write_text(json.dumps({'source': source_hash, 'files': tree(disc)}, indent=2))
            game.mkdir(exist_ok=True)
            stock = (disc / 'sys/main.dol').read_bytes()
            if hashlib.sha256(stock).hexdigest() != ORIGINAL:
                raise RuntimeError('original DOL hash mismatch')
            orig = game / 'main.dol.orig'
            if orig.exists() and orig.read_bytes() != stock:
                raise RuntimeError('refusing to overwrite preserved original DOL')
            orig.write_bytes(stock)
            patched = bytearray(stock)
            for offset, before, after in ((0x21e518, 0x40820038, 0x48000038), (0x21e85c, 0x41820014, 0x48000014)):
                if struct.unpack_from('>I', patched, offset)[0] != before:
                    raise RuntimeError('unexpected patch input instruction')
                struct.pack_into('>I', patched, offset, after)
            if hashlib.sha256(patched).hexdigest() != PATCHED:
                raise RuntimeError('patched DOL hash mismatch')
            (game / 'main.dol').write_bytes(patched)
            run([sys.executable, WC / 'projects/spm/tools/prelink_spm_rel.py', disc / 'files/rel/relF.bin', game / 'spm_linked.rel', game / 'spm_rel_layout.json'], log)
            # Stock audio must retain stock pitch/rate code. Keep the HQ manifest and patched DOL intact.
            source = (WC / 'projects/spm/recomp.yml').read_text()
            source = source.replace('workspace_root: ../..', 'workspace_root: ../wiicompiled')
            source = source.replace('../game/main.dol', '../game/main.dol.orig').replace(PATCHED, ORIGINAL)
            source = '\n'.join(line.split('  # HQ audio')[0] for line in source.splitlines()) + '\n'
            project.write_text(source)
            (STATE / 'audio.json').write_text(json.dumps({'mode': 'stock', 'dol_sha256': ORIGINAL,
                'assets': tree(disc / 'files/sound'), 'overlay': None}, indent=2) + '\n')
        stage('prepare-inputs', {**scripts, 'disc': digest(args.disc), 'manifest': digest(WC / 'projects/spm/recomp.yml')}, prepare,
              lambda: [*map(Path, tree(disc)), game / 'main.dol.orig', game / 'main.dol', game / 'spm_linked.rel', game / 'spm_rel_layout.json', project, STATE / 'audio.json'])
    if selected('translator'):
        stage('translator', {**tree(WC / 'translator', WC / 'Launcher/WiiCompiled.Setup.Common'),
                            'sdk': subprocess.check_output([str(args.dotnet), '--version'], text=True).strip()},
              lambda log: run([args.dotnet, 'build', WC / 'translator/src/Translator.Cli/Translator.Cli.csproj', '-c', 'Release', '--no-restore'], log),
              lambda: [p for p in translator.parent.rglob('*') if p.is_file()])
    if selected('translate'):
        def translate(log):
            cli = [args.dotnet, translator]
            run([*cli, 'translate-recursive', '0x80006124', '--project', project, '--outdir', 'generated/functions', '--output-metadata', 'generated/base_translation_output.json', '--production-source-bundle', 'generated/base_translation_sources.bin', '--no-function-files', '--prune-stale', '--threads', args.jobs], log, WC)
            run([*cli, 'emit-base-manifest', '--project', project, '--out', 'build/base', '--functions-dir', 'generated/functions', '--translation-output-metadata', 'generated/base_translation_output.json', '--region', 'E'], log, WC)
            run([*cli, 'generate-data-init', '--project', project], log, WC)
            run([*cli, 'emit-build-shards', '--project', project, '--base-metadata', 'generated/base_translation_output.json', '--base-functions-dir', 'generated/functions', '--native-source-dir', 'runtime/src', '--out', 'generated/build_shards', '--resumable-functions', 'projects/spm/resumable_functions.inc'], log, WC)
            for patch in PATCHES:
                run([sys.executable, patch, WC / 'generated'], log)
        stage('translate', {**tree(*PATCHES, translator.parent, project, WC / 'projects/spm/MAP.txt', WC / 'projects/spm/resumable_functions.inc', game / 'main.dol.orig', game / 'spm_linked.rel'),
                            'native': tree(WC / 'runtime/src', WC / 'runtime/include')}, translate,
              lambda: list(map(Path, tree(WC / 'generated', WC / 'build/base'))))
    if selected('configure'):
        if args.dawn and digest(args.dawn) != DAWN:
            raise SystemExit('Dawn archive hash mismatch')
        configure = ['cmake', '-S', WC / 'runtime', '-B', build, '-G', 'Ninja',
            f'-DCMAKE_TOOLCHAIN_FILE={args.ndk}/build/cmake/android.toolchain.cmake',
            '-DANDROID_ABI=arm64-v8a', '-DANDROID_PLATFORM=android-30',
            f'-DSDL_AUDIO={"OFF" if args.core else "ON"}', f'-DSDL_OPENGL={"OFF" if args.core else "ON"}',
            f'-DSDL_OPENGLES={"OFF" if args.core else "ON"}', '-DANDROID_STL=c++_static', f'-DMKW_ANDROID_ARCH={args.arch}',
            '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_POSITION_INDEPENDENT_CODE=ON',
            '-DBUILD_SHARED_LIBS=OFF', '-DAURORA_DAWN_PROVIDER=package', '-DAURORA_DAWN_LINKAGE=static',
            *([f'-DAURORA_DAWN_PACKAGE_URL={args.dawn}', f'-DAURORA_DAWN_PACKAGE_URL_HASH=SHA256={DAWN}'] if args.dawn else []),
            f'-DMKW_TRANSLATED_COMPILE_JOBS={args.jobs}', f'-DMKW_BUILD_LIBRETRO={"ON" if args.core else "OFF"}', '-DAURORA_ENABLE_CARD=OFF',
            # (always named: a build without --pgo must not keep the last one's from the cache)
            f'-DMKW_PGO_PROFILE={profile or ""}', f'-DMKW_PGO_CAPTURE={"ON" if args.pgo_capture else "OFF"}']
        stage(configure_stage, {'command': list(map(str, configure)), 'ndk': tree(args.ndk / 'source.properties', args.ndk / 'build/cmake/android.toolchain.cmake', next((args.ndk / 'toolchains/llvm/prebuilt').glob('*/bin/clang'))),
                            'cmake': tree(WC / 'runtime/CMakeLists.txt', WC / 'runtime/cmake', WC / 'aurora-main/cmake', WC / 'aurora-main/CMakeLists.txt', WC / 'aurora-main/extern/CMakeLists.txt'),
                            'shards': digest(WC / 'generated/build_shards/shards.cmake'),
                            **({'profile': digest(profile)} if profile else {})},
              lambda log: run(configure, log), [build / 'build.ninja', build / 'CMakeCache.txt'])
    target = 'spm_libretro' if args.core else 'WiiCompiled'
    product = build / ('spm_libretro.so' if args.core else 'libmain.so')
    if selected('build'):
        stage(('core-build' if args.core else 'build') + suffix, {'source': tree(WC / 'runtime', WC / 'aurora-main', WC / 'generated'),
                        'target': target, 'configure': digest(STATE / (configure_stage + '.json')), 'ndk': tree(args.ndk / 'source.properties', args.ndk / 'build/cmake/android.toolchain.cmake', next((args.ndk / 'toolchains/llvm/prebuilt').glob('*/bin/clang')))},
              lambda log: build_and_check(build, target, args.jobs, profile, log), [product])
        if args.pgo_capture:
            write_capture_manifest(args.ndk)
    if selected('verify'):
        binary = product
        readelf = next((args.ndk / 'toolchains/llvm/prebuilt').glob('*/bin/llvm-readelf'))
        def verify(log):
            if args.core:
                run([sys.executable, ROOT / 'tools/android/verify-binary.py', binary, '--ndk', args.ndk, '--allow-dependency', 'libz.so'], log)
            output = subprocess.check_output([str(readelf), '-h', str(binary)], text=True)
            log.write(output)
            if 'AArch64' not in output or 'DYN' not in output:
                raise RuntimeError('runtime is not an AArch64 shared ELF')
            (STATE / ('runtime-metrics' + suffix + '.json')).write_text(json.dumps({'runtime_sha256': digest(binary),
                'bytes': binary.stat().st_size, 'target': 'Android ARM64'}, indent=2) + '\n')
        stage(('core-verify' if args.core else 'verify') + suffix, tree(binary, readelf), verify, [STATE / ('runtime-metrics' + suffix + '.json')])


if __name__ == '__main__':
    main()
