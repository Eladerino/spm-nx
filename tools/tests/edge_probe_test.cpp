// edge_probe.h: when a resting pointer's spot is counted, and who is taken for the caller.
#include "edge_probe.h"
#include "edge_probe_hook.h"

#include <cstdio>

static int failed = 0, checks = 0;
static void check(bool ok, const char* what) {
    ++checks;
    if (!ok) { ++failed; std::printf("FAIL %s\n", what); }
}

bool g_spmEdgeProbe = true;
static EdgeProbe::Stack stack;
static EdgeProbe::Spot spot;
void SpmEdgeProbeEnter(uint32_t address, SpmEdgeProbe& call) {
    call.address = address;
    call.at = stack.Enter(address);
    if (spot.Counting()) call.order = spot.Next();
}
void SpmEdgeProbeLeave(const SpmEdgeProbe& call, const uint32_t* r3) {
    if (spot.Counting()) spot.Call(stack.Caller(call.at), call.address, call.order, r3 && *r3 != 0);
    stack.Leave(call.at);
}

static uint32_t r3;
static void Pick() { SpmEdgeProbe p(0x80000003u, &r3); r3 = 1; }
static void Guide(float x) { SpmEdgeProbe p(0x80000002u, &r3); r3 = 0; if (x < 1.f) { Pick(); Pick(); } }
static void Frame(float x) { SpmEdgeProbe p(0x80000001u, nullptr); Guide(x); r3 = 7; }

static EdgeProbe::Calls counted(uint32_t caller, uint32_t callee) {
    const auto it = spot.Counted().find(uint64_t(caller) << 32 | callee);
    return it == spot.Counted().end() ? EdgeProbe::Calls{} : it->second;
}

static int rest(float x, int frames) {  // how many spots came out ready
    int ready = 0;
    for (int i = 0; i < frames; ++i) {
        ready += spot.Frame(true, x, 0.1f);
        if (!ready) Frame(x);
    }
    return ready;
}

int main() {
    using namespace EdgeProbe;
    check(rest(0.9f, kSettleFrames + kCountFrames) == 0, "the first frame on a spot is not yet rest");
    check(rest(0.9f, 1) == 1, "then it is ready once");
    check(counted(0x80000002u, 0x80000003u).count == 2u * kCountFrames, "both picks of every counted frame, under who made them");
    check(counted(0x80000002u, 0x80000003u).nonzero == 2u * kCountFrames, "which returned something");
    check(counted(0x80000001u, 0x80000002u).count == uint32_t(kCountFrames), "the guide once a frame");
    check(counted(0x80000002u, 0x80000003u).first == 2, "third to begin in the frame");
    check(counted(0, 0x80000001u).count == uint32_t(kCountFrames) && counted(0, 0x80000001u).nonzero == 0, "no caller and no result known");
    check(rest(0.9f, 200) == 0, "a spot is counted once");

    check(rest(1.1f, 200) == 1, "the next spot, straight from the last");
    check(counted(0x80000002u, 0x80000003u).count == 0, "nothing of the last spot is left, and the pick is gone");
    check(counted(0x80000001u, 0x80000002u).count == uint32_t(kCountFrames), "the guide still runs");

    check(!spot.Frame(false, 1.1f, 0.1f) && rest(1.1f, kSettleFrames + kCountFrames) == 0, "putting the pointer away starts over");
    for (int i = 0; i < 300; ++i) check(!spot.Frame(true, 0.001f * float(i), 0.1f), "a moving pointer is never counted");

    // Her work memory: the pick clears the word, then finds something inside the edge.
    uint8_t work[kWatchBytes] = {};
    Watch watch;
    work[0x10] = 1;
    watch.Start(work);
    watch.Look(work, 1);
    check(watch.Changes().empty() && watch.Holds(0x10) && !watch.Holds(0x14), "nothing has changed yet");
    work[0x10] = 0;
    watch.Look(work, 2);
    work[0x13] = 9;
    work[kWatchBytes - 1] = 5;
    watch.Look(work, 3);
    work[0x13] = 8;
    watch.Look(work, 3);
    const auto changed = [&](uint32_t who, uint32_t at, Watch::Change how) {
        const auto it = watch.Changes().find(uint64_t(who) << 32 | at | how);
        return it == watch.Changes().end() ? 0u : it->second;
    };
    check(changed(2, 0x10, Watch::kCleared) == 1 && changed(3, 0x10, Watch::kSet) == 1, "who cleared it and who set it");
    check(changed(3, 0x10, Watch::kOther) == 1 && changed(3, kWatchBytes - 4, Watch::kSet) == 1 && watch.Changes().size() == 4, "and who changed it after");
    watch.Start(work);
    check(watch.Changes().empty() && watch.Holds(0x10), "the next spot starts clean");
    Spot arriving;
    arriving.Frame(true, 0.2f, 0.f);
    check(arriving.Arrived() && !arriving.Frame(true, 0.2f, 0.f) && !arriving.Arrived(), "arrived for one frame");
    check(!arriving.Frame(false, 0.2f, 0.f) && !arriving.Arrived(), "a pointer put away arrives nowhere");

    Stack s;
    const int outer = s.Enter(1), lost = s.Enter(2);
    s.Enter(3);  // leaves without returning
    s.Leave(outer);
    check(s.depth == 0 && lost == 1, "a call that never returned drops off with the one that made it");
    for (int i = 0; i < 2 * Stack::kDeepest; ++i) s.Enter(uint32_t(i));
    check(s.Caller(Stack::kDeepest + 5) == 0 && s.Caller(Stack::kDeepest) == uint32_t(Stack::kDeepest) - 1, "deeper than it holds: no caller, no crash");
    g_spmEdgeProbe = false;
    const int before = stack.depth;
    { SpmEdgeProbe off(1u, nullptr); check(off.at == -1 && stack.depth == before, "switched off it does nothing"); }

    std::printf("edge_probe: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
