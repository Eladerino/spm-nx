#pragma once
// What tools/patch-edge-probe.py puts at the top of every translated function of the PC test tree. See edge_probe.h.
#include <cstdint>

extern bool g_spmEdgeProbe;
void SpmEdgeProbeEnter(uint32_t address, struct SpmEdgeProbe& call);
void SpmEdgeProbeLeave(const struct SpmEdgeProbe& call, const uint32_t* r3);

struct SpmEdgeProbe {
    SpmEdgeProbe(uint32_t address, const uint32_t* r3) : r3_(r3) {
        if (__builtin_expect(g_spmEdgeProbe, 0)) SpmEdgeProbeEnter(address, *this);
    }
    ~SpmEdgeProbe() {
        if (__builtin_expect(at >= 0, 0)) SpmEdgeProbeLeave(*this, r3_);
    }
    SpmEdgeProbe(const SpmEdgeProbe&) = delete;
    SpmEdgeProbe& operator=(const SpmEdgeProbe&) = delete;

    int at = -1;            // its place on the guest thread's stack; -1: not followed
    int thread = 0;
    uint32_t address = 0, order = ~0u;  // (~0: it began before the counting)

private:
    const uint32_t* r3_;  // null where a function hands its result back another way
};
