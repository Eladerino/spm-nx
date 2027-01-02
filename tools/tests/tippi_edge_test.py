#!/usr/bin/env python3
"""The hook that lets Tippi choose past a 16:9 picture's edge: where it lands, and that every build has it."""
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
PATCH = REPO / 'switch/scripts/patch-tippi-edge.py'
HOOK = 'SpmTippiEdge spmTippiEdge(ctx);'
SHARD = '''#include "abi_bridge.h"
extern "C" void func_80246F08(CpuContext* MKW_RESTRICT ctx)
{
    if (ctx->gpr[4]) { ctx->gpr[3] = 0; return; }
    ctx->gpr[3] = ctx->gpr[5];
}
'''
MAIN = '''#include <cstdint>
struct CpuContext { uint32_t gpr[32]; };
#define MKW_RESTRICT
extern "C" void func_80246F08(CpuContext* MKW_RESTRICT ctx);
struct SpmTippiEdge { explicit SpmTippiEdge(CpuContext* ctx); ~SpmTippiEdge(); CpuContext* ctx_; };
static uint32_t g_seen = 9;
SpmTippiEdge::SpmTippiEdge(CpuContext* ctx) : ctx_(ctx) {}
SpmTippiEdge::~SpmTippiEdge() { g_seen = ctx_->gpr[3]; ctx_->gpr[3] = 1; }
static bool call(uint32_t early, uint32_t answer) {
    CpuContext ctx{};
    ctx.gpr[3] = 7, ctx.gpr[4] = early, ctx.gpr[5] = answer;
    func_80246F08(&ctx);
    return ctx.gpr[3] == 1 && g_seen == (early ? 0 : answer);
}
int main() { return !(call(1, 1) && call(0, 1) && call(0, 0)); }
'''


def run(folder):
    return subprocess.run([sys.executable, PATCH, folder], capture_output=True, text=True).returncode


def main():
    with tempfile.TemporaryDirectory() as temp:
        temp = Path(temp)
        shards = temp / 'build_shards/base_common'
        shards.mkdir(parents=True)
        shard = shards / 'a.cpp'
        assert run(temp) != 0, 'no function, no build'
        for text in (SHARD, SHARD.replace('\n', '\r\n')):
            shard.write_bytes(text.encode())
            assert run(temp) == 0
            once = shard.read_bytes()
            assert once.count(HOOK.encode()) == 1 and (b'\r\n' in once) == (once.count(b'\n') == once.count(b'\r\n'))
            assert run(temp) == 0 and shard.read_bytes() == once, 'twice is once'
        (shards / 'b.cpp').write_text(SHARD)
        assert run(temp) != 0, 'two of them: not the code it expects'
        # The answer is turned after the function has given its own, on every way out of it.
        shard.write_text(once.decode().replace('\r\n', '\n'))
        (temp / 'abi_bridge.h').write_text('#pragma once\n#include <cstdint>\nstruct CpuContext { uint32_t gpr[32]; };\n#define MKW_RESTRICT\n')
        (temp / 'main.cpp').write_text(MAIN)
        subprocess.run(['c++', '-std=c++20', '-O2', f'-I{temp}', shard, temp / 'main.cpp', '-o', temp / 'run'], check=True)
        subprocess.run([temp / 'run'], check=True)
    members = [line.strip() for line in (REPO / 'wiicompiled/runtime/src/spm_tippi_edge.cpp').read_text(encoding='utf-8')
               .split('struct SpmTippiEdge {')[1].split('};')[0].splitlines()[1:]]
    assert 'struct SpmTippiEdge { ' + ' '.join(members) + ' };' in PATCH.read_text(encoding='utf-8'), 'one size in both'
    for build, name in (('switch/scripts/build-switch.sh', 'patch-tippi-edge.py'), ('tools/android/pipeline.py', "'tippi-edge'"),
                        ('tools/build-spm.ps1', "'tippi-edge'")):
        assert name in (REPO / build).read_text(encoding='utf-8'), build
    windows = (REPO / 'tools/build-spm.ps1').read_text(encoding='utf-8')
    assert windows.index("'tippi-edge'") < windows.index('patch-edge-probe.py'), 'the PC test sees the answer the game gets'
    print('tippi_edge_test.py: 0 failed')


if __name__ == '__main__':
    main()
