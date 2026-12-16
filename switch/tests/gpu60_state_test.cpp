// Host tests for switch/include/gpu60_state.h (gpu60 exact state bundle).
// Build: c++ -std=c++17 -I switch/include switch/tests/gpu60_state_test.cpp
#include "gpu60_state.h"
#include <cassert>
#include <cstdio>
using namespace swdk::gpu60;
int main() {
    // group = OR of individuals; bisect is group off + one key
    assert(effective_mask(false, 0) == 0);
    assert(effective_mask(true, 0) == kAll);
    assert(effective_mask(false, kBindDedup) == kBindDedup);
    assert(effective_mask(true, kBindDedup) == kAll);  // a 0 key cannot subtract
    assert(effective_mask(false, 0xFFFFu) == kAll);
    // blend identity: exhaustive over the small fields that must match
    BlendFacts ok{true, true, kLogicOpCopy, kCompareAlways, kBlendOpAdd, kBlendFactorOne,
                  kBlendFactorZero, kBlendOpAdd, kBlendFactorOne, kBlendFactorZero};
    assert(blend_is_identity(ok));
    BlendFacts b = ok; b.enabled = false; assert(!blend_is_identity(b));
    b = ok; b.finiteUnormTarget = false; assert(!blend_is_identity(b));  // float/NaN target
    b = ok; b.dstColor = kBlendFactorOne; assert(!blend_is_identity(b));
    b = ok; b.srcAlpha = 5; assert(!blend_is_identity(b));  // dst-alpha constant class
    b = ok; b.alphaOp = 2; assert(!blend_is_identity(b));
    b = ok; b.logicOp = 0; assert(!blend_is_identity(b));
    b = ok; b.alphaCompareOp = 2; assert(!blend_is_identity(b));
    // finite arithmetic witness: src*1 + dst*0 == src for all unorm bytes
    for (int s = 0; s < 256; s++)
        for (int d = 0; d < 256; d++) assert(s * 1 + d * 0 == s);
    // depth noop
    assert(depth_is_noop(true, false, false, kCompareAlways));
    assert(!depth_is_noop(true, true, false, kCompareAlways));
    assert(!depth_is_noop(true, false, true, kCompareAlways));  // stencil consumes it
    assert(!depth_is_noop(true, false, false, 2));
    assert(!depth_is_noop(false, false, false, kCompareAlways));
    // slot cache: first bind emits, exact repeat skips, any word change emits
    SlotCache<16> c;
    assert(!c.already(0, 0x1000, 3840));
    assert(c.already(0, 0x1000, 3840));
    assert(!c.already(0, 0x2000, 3840));  // the per-draw uniform offset
    assert(!c.already(0, 0x2000, 1024));
    assert(!c.already(1, 0x2000, 1024));  // slots are independent
    c.reset();
    assert(!c.already(0, 0x2000, 1024));  // a new pass rebinds once
    assert(!c.already(16, 1, 1));         // out of range never skips
    assert(kAll == 0x5Fu && !(kAll & (1u << 5)));  // six items, flown mask, bit 5 unused
    std::printf("GPU60-STATE-TEST PASS\n");
    return 0;
}
