#pragma once
// Which of the game's functions behave differently once the pointer passes the 16:9 view's edge: the counting.
// A test on the PC only. tools/patch-edge-probe.py puts SpmEdgeProbe at the top of every translated function of a tree
// made for it (build-spm.ps1 -EdgeProbe), and SPM_EDGE_PROBE=<file> turns it on. No other build holds a hook.
//
// While the pointer rests on one spot, every call is counted under who made it, with whether it returned nothing (r3 of
// 0) and where in the frame it came. tools/edge-probe.py compares the spots just inside the edge with those outside.
// No game and no clock in here, so tools/tests/edge_probe_test.cpp checks it on its own.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace EdgeProbe {

constexpr int kSettleFrames = 30;  // the cursor trails the pointer, and the ring needs a moment to change
constexpr int kCountFrames = 60;

// Who is running, one of these per guest thread. Calls that leave without returning drop off at the next return below.
struct Stack {
    static constexpr int kDeepest = 512;
    uint32_t fn[kDeepest] = {};
    int depth = 0;

    int Enter(uint32_t address) {  // where it sits, for Leave; the caller is Caller(there)
        const int at = depth++;
        if (at < kDeepest) fn[at] = address;
        return at;
    }
    uint32_t Caller(int at) const { return at > 0 && at <= kDeepest ? fn[at - 1] : 0; }
    void Leave(int at) { depth = at; }
};

struct Calls {
    uint32_t count = 0, nonzero = 0;
    uint32_t first = ~0u;  // the earliest it ever came within a frame: what comes first is nearest the cause
};

class Spot {
public:
    // Once a frame with the pointer the game just read. True when a spot has been counted and is ready in Counted().
    bool Frame(bool up, float x, float y) {
        order_ = 0;
        const bool rests = up && up_ && std::fabs(x - x_) < 5e-4f && std::fabs(y - y_) < 5e-4f;
        up_ = up;
        x_ = x;
        y_ = y;
        if (!rests) {
            age_ = 0;
            return false;
        }
        ++age_;
        if (age_ == kSettleFrames) calls_.clear();
        return age_ == kSettleFrames + kCountFrames;
    }
    bool Counting() const { return age_ >= kSettleFrames && age_ < kSettleFrames + kCountFrames; }
    uint32_t Next() { return order_++; }
    void Call(uint32_t caller, uint32_t callee, uint32_t order, bool nonzero) {
        Calls& c = calls_[uint64_t(caller) << 32 | callee];
        ++c.count;
        c.nonzero += nonzero;
        if (order < c.first) c.first = order;
    }
    const std::unordered_map<uint64_t, Calls>& Counted() const { return calls_; }

private:
    std::unordered_map<uint64_t, Calls> calls_;
    bool up_ = false;
    float x_ = 0.f, y_ = 0.f;
    int age_ = 0;
    uint32_t order_ = 0;
};

} // namespace EdgeProbe
