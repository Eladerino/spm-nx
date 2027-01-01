#pragma once
// Which of the game's functions behave differently once the pointer passes the 16:9 view's edge: the counting.
// A test on the PC only. tools/patch-edge-probe.py puts SpmEdgeProbe at the top of every translated function of a tree
// made for it (build-spm.ps1 -EdgeProbe), and SPM_EDGE_PROBE=<file> turns it on. No other build holds a hook.
//
// While the pointer rests on one spot, every call is counted under who made it, with whether it returned nothing (r3 of
// 0) and where in the frame it came. From the moment the pointer moves there, it also keeps who changes which word of
// Tippi's own work memory, so what she points at can be told even where the calls stay the same. tools/edge-probe.py
// compares the spots just inside the edge with those outside.
// No game and no clock in here, so tools/tests/edge_probe_test.cpp checks it on its own.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <unordered_map>

namespace EdgeProbe {

constexpr int kSettleFrames = 30;  // the cursor trails the pointer, and the ring needs a moment to change
constexpr int kCountFrames = 30;
constexpr uint32_t kWatchBytes = 0x400;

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

// Who changes a piece of the game's memory: looked at whenever a function begins or ends, so a change belongs to the one
// that was running until then. Words are big-endian, but only whether they are 0 matters here.
class Watch {
public:
    enum Change : uint32_t { kSet = 0, kCleared = 1, kOther = 2 };  // from 0, to 0, neither

    void Start(const uint8_t* now) { std::memcpy(last_, now, sizeof last_); changes_.clear(); }
    void Look(const uint8_t* now, uint32_t running) {
        if (std::memcmp(last_, now, sizeof last_) == 0) return;
        for (uint32_t at = 0; at < kWatchBytes; at += 4) {
            uint32_t was, is;
            std::memcpy(&was, last_ + at, 4);
            std::memcpy(&is, now + at, 4);
            if (was != is) ++changes_[uint64_t(running) << 32 | at | (was == 0 ? kSet : is == 0 ? kCleared : kOther)];
        }
        std::memcpy(last_, now, sizeof last_);
    }
    const std::unordered_map<uint64_t, uint32_t>& Changes() const { return changes_; }  // function << 32 | offset | Change
    bool Holds(uint32_t at) const {  // whether the word at `at` is anything but 0
        uint32_t is;
        std::memcpy(&is, last_ + at, 4);
        return is != 0;
    }

private:
    uint8_t last_[kWatchBytes] = {};
    std::unordered_map<uint64_t, uint32_t> changes_;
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
    bool Arrived() const { return up_ && age_ == 0; }  // the pointer has just moved here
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
