#pragma once
// gpu60 small exact state bundle: pure decision logic, host-tested in
// switch/tests/gpu60_state_test.cpp. No deko3d types here so the tests build
// anywhere; wgpu_encode.cpp maps the hardware state onto these plain values
// (the numeric constants below are deko3d.h's, static-asserted at the use site).
#include <cstdint>
#include <cstring>

namespace swdk::gpu60 {

// One bit per individual toggle. Semantics, precisely: the effective state of
// an item is (gpu60state group) OR (its individual key). Bisect therefore
// runs group=0 plus exactly one individual key; an individual 0 cannot
// subtract an item from an enabled group.
enum Toggle : uint32_t {
    kBindDedup = 1u << 0,  // dkbinddedup
    kIbKeep = 1u << 1,     // dkibkeep
    kEmptyVb = 1u << 2,    // dkemptyvb
    kBlendOff = 1u << 3,   // gxblendoff
    kDepthOff = 1u << 4,   // gxdepthoff
    // bit 5 is intentionally unused: the decode-side item it carried in the
    // instrument build was dropped (2 pipeline-cache conflict creates/f in
    // two scenes, no measurable GPU share), and keeping the gap preserves
    // the flown six-item mask 0x5f.
    kPipeDedup = 1u << 6,  // dkpipededup
    kAll = 0x5Fu,
};
inline uint32_t effective_mask(bool group, uint32_t individuals) {
    return (group ? kAll : 0u) | (individuals & kAll);
}

// deko3d.h values (asserted in wgpu_encode.cpp)
constexpr uint32_t kBlendOpAdd = 1, kBlendFactorZero = 1, kBlendFactorOne = 2;
constexpr uint32_t kCompareAlways = 8, kLogicOpCopy = 3;

// gxblendoff gate: blend enabled for the target, colour AND alpha both
// Add/One/Zero, logic op Copy, alpha compare Always, and the pass target is
// a finite unorm format (the caller proves the format; a float target could
// hold NaN/Inf, where dst*0 is not 0). Then src*1 + dst*0 == src exactly
// for every finite src/dst, so disabling blend is bit-identical.
struct BlendFacts {
    bool enabled = false, finiteUnormTarget = false;
    uint32_t logicOp = 0, alphaCompareOp = 0;
    uint32_t colorOp = 0, srcColor = 0, dstColor = 0;
    uint32_t alphaOp = 0, srcAlpha = 0, dstAlpha = 0;
};
inline bool blend_is_identity(const BlendFacts& b) {
    return b.enabled && b.finiteUnormTarget && b.logicOp == kLogicOpCopy &&
           b.alphaCompareOp == kCompareAlways && b.colorOp == kBlendOpAdd && b.srcColor == kBlendFactorOne &&
           b.dstColor == kBlendFactorZero && b.alphaOp == kBlendOpAdd && b.srcAlpha == kBlendFactorOne &&
           b.dstAlpha == kBlendFactorZero;
}

// gxdepthoff gate: test on, compare Always, no depth write, and NO stencil
// test (stencil pass/depth-fail ops consume the depth result, and a disabled
// test's result is not desk-proven). Always+no-write admits every fragment
// and writes no depth, exactly what a disabled test does.
inline bool depth_is_noop(bool testEnable, bool writeEnable, bool stencilEnable, uint32_t compareOp) {
    return testEnable && !writeEnable && !stencilEnable && compareOp == kCompareAlways;
}

// Per-slot bind cache (dkbinddedup). One cache per stage and kind, reset at
// every pass begin: within a pass a descriptor handle cannot be recycled
// (sampler LRU eviction requires a completed older serial, image views are
// held by the encoder), and a buffer extent is an address+size, so equality
// of the cached words is equality of the bound state.
template <uint32_t N>
struct SlotCache {
    uint64_t a[N] = {};
    uint32_t b[N] = {};
    bool valid[N] = {};
    void reset() { std::memset(valid, 0, sizeof valid); }
    // True when the slot already holds exactly this value (skip the bind);
    // otherwise records it and returns false (emit the bind).
    bool already(uint32_t slot, uint64_t x, uint32_t y) {
        if (slot >= N) return false;
        if (valid[slot] && a[slot] == x && b[slot] == y) return true;
        valid[slot] = true;
        a[slot] = x;
        b[slot] = y;
        return false;
    }
    void note(uint32_t slot, uint64_t x, uint32_t y) {
        if (slot >= N) return;
        valid[slot] = true;
        a[slot] = x;
        b[slot] = y;
    }
};

}  // namespace swdk::gpu60
