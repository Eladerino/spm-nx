// Host tests for switch/include/gpu60_stage.h (dkdirectstage + nosnapcopy).
// Build: c++ -std=c++17 -I switch/include switch/tests/gpu60_stage_test.cpp
#include "gpu60_stage.h"
#include <cassert>
#include <cstdio>
using namespace swdk::gpu60stage;
int main() {
    // Aurora's real shapes: 37 MiB staging (V3 U24 I2 S8), arenas at
    // 0/3/27/29 MiB, MapWrite|CopySrc into CopyDst shared buffers.
    const uint64_t MiB = 1ull << 20;
    StageCopyFacts f{"Staging Buffer 1", "Shared Uniform Buffer", 37 * MiB, 24 * MiB,
                     3 * MiB, 0, 1500000, kUsageMapWrite | kUsageCopySrc, 0x40 | kUsageCopyDst};
    assert(stage_copy_arena(f) == 1);
    StageCopyFacts g = f;
    g.dstLabel = "Shared Vertex Buffer"; g.dstSize = 3 * MiB; g.srcOffset = 0;
    assert(stage_copy_arena(g) == 0);
    g = f; g.dstLabel = "Shared Index Buffer"; g.dstSize = 2 * MiB; g.srcOffset = 27 * MiB;
    assert(stage_copy_arena(g) == 2);
    g = f; g.dstLabel = "Shared Storage Buffer"; g.dstSize = 8 * MiB; g.srcOffset = 29 * MiB;
    assert(stage_copy_arena(g) == 3);  // 29+8 == 37 exactly
    // every deviation falls back to the real copy
    g = f; g.srcLabel = "Staging Buffer"; assert(stage_copy_arena(g) < 0);
    g = f; g.srcLabel = "Staging Buffer 12"; assert(stage_copy_arena(g) < 0);
    g = f; g.dstLabel = "depth peek storage"; assert(stage_copy_arena(g) < 0);
    g = f; g.dstOffset = 256; assert(stage_copy_arena(g) < 0);
    g = f; g.size = 0; assert(stage_copy_arena(g) < 0);
    g = f; g.size = f.dstSize + 4; assert(stage_copy_arena(g) < 0);
    g = f; g.srcOffset = 3 * MiB + 128; assert(stage_copy_arena(g) < 0);  // alignment
    g = f; g.srcOffset = 14 * MiB; assert(stage_copy_arena(g) < 0);  // full dst must fit
    g = f; g.srcUsage = kUsageCopySrc; assert(stage_copy_arena(g) < 0);
    g = f; g.dstUsage = 0x40; assert(stage_copy_arena(g) < 0);
    g = f; g.srcOffset = ~0ull - 255; assert(stage_copy_arena(g) < 0);  // no overflow

    // remap lifetime: batch sets, slots inherit, next slot clears empties
    int slot0, slot1, v, u, i, s, other;
    RemapTable t;
    assert(!t.active() && !t.find(&v));
    assert(t.note_source(&slot0));
    t.set(0, &slot0, &v, 0); t.set(1, &slot0, &u, 3 * MiB);
    t.set(2, &slot0, &i, 27 * MiB); t.set(3, &slot0, &s, 29 * MiB);
    assert(t.active());
    assert(t.find(&u) && t.find(&u)->src == &slot0 && t.find(&u)->srcOffset == 3 * MiB);
    assert(!t.find(&other) && !t.find(nullptr));
    assert(!t.note_source(&slot0));  // same batch, more copies
    // next batch from slot1 with an empty vertex arena: vertex must bind
    // the shared destination again, never the old slot
    assert(t.note_source(&slot1));
    t.set(1, &slot1, &u, 3 * MiB);
    assert(!t.find(&v) && !t.find(&i) && !t.find(&s));
    assert(t.find(&u)->src == &slot1);
    // toggle off: a real copy erases its arena
    t.erase(1);
    assert(!t.active());
    t.set(9, &slot1, &v, 0); t.erase(-1);  // out of range is inert
    assert(!t.active());

    // nosnapcopy: only the measured full-target shape skips
    NosnapFacts n{true, false, false, true, true, true, 1};
    assert(nosnap_decide(n) == Nosnap::kSkip);
    NosnapFacts m = n; m.on = false; assert(nosnap_decide(m) == Nosnap::kKeepOff);
    m = n; m.msaaSamples = 4; assert(nosnap_decide(m) == Nosnap::kKeepMsaa);
    m = n; m.offscreen = true; assert(nosnap_decide(m) == Nosnap::kKeepOffscreen);
    m = n; m.sameTexture = true; assert(nosnap_decide(m) == Nosnap::kKeepSameTexture);
    m = n; m.fullRect = false; assert(nosnap_decide(m) == Nosnap::kKeepCropped);
    m = n; m.hasTarget = false; assert(nosnap_decide(m) == Nosnap::kKeepMissing);
    m = n; m.hasSource = false; assert(nosnap_decide(m) == Nosnap::kKeepMissing);
    // interpolation fail-safe: any active target stands direct staging down
    assert(direct_stage_enabled(true, 0));
    assert(!direct_stage_enabled(true, 120));
    assert(!direct_stage_enabled(true, 240));
    assert(!direct_stage_enabled(false, 0));
    std::printf("GPU60-STAGE-TEST PASS\n");
    return 0;
}
