#!/usr/bin/env python3
"""tools/patch-edge-probe.py and tools/edge-probe.py on made-up code and counts."""
import importlib.util
import re
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]


def load(name):
    spec = importlib.util.spec_from_file_location(name.replace('-', '_'), REPO / f'tools/{name}.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


SHARD = '''// shard
#include "abi_bridge.h"
#include "shard_x_traits.h"
extern "C" uint64_t func_80001000_sf(uint32_t native_r3);
extern "C" void func_80002000(CpuContext* MKW_RESTRICT ctx);
extern "C" void func_80001000(CpuContext* MKW_RESTRICT ctx)
{
    goto loc_80001000;
loc_80001000:
    return;
}
extern "C" MKW_PPC_NO_INLINE uint64_t func_80001000_sf(uint32_t native_r3)
{
    return native_r3;
}
template <bool gqr_entry_profile>
MKW_PPC_NO_INLINE static void func_80002000_gqr_impl(CpuContext* MKW_RESTRICT ctx)
{
}
extern "C" void func_80002000(CpuContext* MKW_RESTRICT ctx)
{
    func_80002000_gqr_impl<true>(ctx);
}
#line 1 "func_80003000.cpp"
#include <cstdint>
#include "abi_bridge.h"
extern "C" void named(CpuContext* MKW_RESTRICT ctx)
{
}
'''


def spots(tool, change):
    """What the run writes: each spot of the script, with `change(right, inside)` giving its calls."""
    out = ''
    for event in tool.script()[0].split(',')[18:]:
        x, y = map(float, re.search(r'P(-?[\d.]+)_(-?[\d.]+)', event).groups())
        out += f'spot {x:.4f} {y:.4f} control 0 frames 60 mac_02\n'
        out += ''.join(f'{a} {b} {n} {r} {o}\n' for a, b, n, r, o in change(x > 0, abs(x) < tool.GAIN))
    return out


def main():
    patcher, tool = load('patch-edge-probe'), load('edge-probe')
    for text in (SHARD, SHARD.replace('\n', '\r\n')):
        new, hooked, nameless = patcher.patch(text)
        assert hooked == 3 and nameless == ['named'], (hooked, nameless)
        assert new.count('SpmEdgeProbe spmEdgeProbe(0x80001000u, &ctx->gpr[3]);') == 1
        assert new.count('SpmEdgeProbe spmEdgeProbe(0x80001000u, nullptr);') == 1
        assert new.index('abi_bridge.h') < new.index('edge_probe_hook.h') < new.index('SpmEdgeProbe spm') < new.index('#line 1')
        assert patcher.patch(new) == (new, 0, []), 'twice is once'
        assert ('\r\n' in text) == (new.count('\n') == new.count('\r\n')), 'line ends kept'
    with tempfile.TemporaryDirectory() as temp:
        temp = Path(temp)
        (temp / 'build_shards/base_common').mkdir(parents=True)
        shard = temp / 'build_shards/base_common/a.cpp'
        shard.write_text(SHARD + 'extern "C" void func_800496B0(CpuContext* MKW_RESTRICT ctx)\n{\n}\n')
        for script in ('tools/patch-edge-probe.py', 'switch/scripts/patch-stage-wings.py', 'tools/patch-edge-probe.py'):
            subprocess.run([sys.executable, REPO / script, temp], check=True, stdout=subprocess.DEVNULL)
        assert shard.read_text().count('SpmEdgeProbe spm') == 4 and 'SpmStageActor spmStageActor(ctx);' in shard.read_text()
        # It compiles and links as the build would: the real hook header, a stand-in context.
        (temp / 'abi_bridge.h').write_text('#pragma once\n#include <cstdint>\nstruct CpuContext { uint32_t gpr[32]; };\n#define MKW_RESTRICT\n'
                                           '#define MKW_PPC_NO_INLINE __attribute__((noinline))\n')
        (temp / 'shard_x_traits.h').write_text('')
        subprocess.run(['c++', '-std=c++20', '-Wall', '-Wextra', '-Wno-unused-parameter', '-fsyntax-only', f'-I{temp}',
                        f'-I{REPO / "wiicompiled/runtime/include"}', shard], check=True)

        names = {'8011F9B0': 'runMode2Main'}
        always = [('00000000', '8011F278', 60, 0, 5), ('8011F278', '8011F9B0', 60, 60, 6)]

        def asked(change):
            (temp / 'calls.txt').write_text(spots(tool, change))
            return tool.report(tool.read(temp / 'calls.txt'), names)

        text = asked(lambda right, inside: always + ([('8011F9B0', '80056948', 120, 120, 9), ('80056948', '8006ED14', 600, 0, 10)] if inside else []))
        decided, follows = text.split('WHAT FOLLOWS')
        assert '4 of 4, call 9: 8011F9B0 runMode2Main -> 80056948 stops' in decided and '80056948 -> 8006ED14' not in decided, text
        assert '80056948 -> 8006ED14 stops' in follows, text
        text = asked(lambda right, inside: always + [('8011F9B0', '80056948', 60, 60 if inside or not right else 0, 9)])
        assert '2 of 4, call 9: 8011F9B0 runMode2Main -> 80056948 now returns 0' in text, text
        assert 'NO ANSWER: nothing' in asked(lambda right, inside: always)
        (temp / 'calls.txt').write_text(spots(tool, lambda r, i: always).replace('control 0', 'control 1'))
        assert 'NO ANSWER: no side' in tool.report(tool.read(temp / 'calls.txt')), 'Tippi never came out'
        assert 'NO ANSWER' in tool.report([])
    events, places = tool.script()
    assert len(places) == 32 and '45000:P0.4748_0.1319:3000' in events, events
    assert all(abs(x) * tool.GAIN < 1 for x, _ in places)
    print('edge_probe: hooks, script and report, 0 failed')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
