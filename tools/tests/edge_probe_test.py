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


STEP, HOUSES = 0.5, ((-2.35, -1.55), (-0.45, 0.45), (1.0, 1.9), (2.6, 3.4))  # in half views, along the street


def run(tool, limit, tippi=True):
    """What a run writes: houses under the pointer at some stops, and a pick that stops past `limit`."""
    out, mario = '', 0.0
    for event in tool.script()[0].split(',')[18:]:
        token = event.split(':')[1]
        if token in ('DOWN', 'UP'):
            mario += STEP if token == 'DOWN' else -STEP
            continue
        x, y = map(float, re.match(r'P(-?[\d.]+)_(-?[\d.]+)', token).groups())
        over = any(a < mario + x / tool.GAIN < b for a, b in HOUSES)
        picked = over and abs(x) / tool.GAIN < limit
        out += f'spot {x:.4f} {y:.4f} control {0 if tippi else 1} frames 30 mario {mario * 304:.1f} mac_02 2D\n'
        out += '00000000 8011F278 30 0 5\n8011F278 8011F9B0 30 30 6\nwrite 8011F9B0 020 changes 30\nholds 020\n'
        out += f'8011F9B0 80056948 30 {30 if over else 0} 9\n'
        if over:
            out += '80056948 8006ED14 30 30 10\n'
        if picked:
            out += '8011F9B0 80120B94 30 30 12\n80120B94 80120C20 30 0 13\nwrite 80120B94 034 sets 1\nholds 034\n'
        else:
            out += '8011F9B0 80120EA4 30 0 12\n'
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

        def asked(text):
            (temp / 'calls.txt').write_text(text)
            return tool.report(tool.read(temp / 'calls.txt'), names)

        text = asked(run(tool, 1.0))
        memory, decided, follows, instead, both = text.split('\n\n')[1:]
        assert "80120B94 sets Tippi's work +034" in memory and '+020' not in memory, text
        assert '8011F9B0 runMode2Main calls 80120B94' in decided and '80120C20' not in decided, text
        assert '80120B94 calls 80120C20' in follows and 'outside 22 of 22' in instead and 'calls 80120EA4' in instead, text
        assert 'gets something from 80056948' in both and '80056948 calls 8006ED14' in both, text
        text = asked(run(tool, 9.0))
        assert 'NO ANSWER: nothing stops at the edge. Something was under the pointer on both sides.' in text, text
        HOUSES_KEPT = globals()['HOUSES']
        globals()['HOUSES'] = ()
        assert 'Nothing was ever under the pointer.' in asked(run(tool, 1.0))
        globals()['HOUSES'] = HOUSES_KEPT
        assert 'Tippi NOT out at 55' in asked(run(tool, 1.0, tippi=False)) and 'too few spots' in asked(run(tool, 1.0, tippi=False))
        assert 'NO ANSWER' in tool.report([])
    events, places, over = tool.script()
    assert len(places) == 55 and '45000:P0.0000_-0.0527:2000,47000:P0.4853_-0.0527:1700' in events, events
    times = [(int(a), int(c)) for a, _, c in (e.split(':') for e in events.split(','))]
    assert all(a + c <= b for (a, c), (b, _) in zip(times, times[1:])) and sum(times[-1]) == over < 175000, 'one thing at a time'
    assert all(abs(x) * tool.GAIN < 1 for x, _ in places)
    print('edge_probe: hooks, script and report, 0 failed')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
