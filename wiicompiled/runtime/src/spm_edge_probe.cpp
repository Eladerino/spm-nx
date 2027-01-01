// The game side of edge_probe.h: which guest thread is running, the pointer the game read, and the file it all goes to.
#include "edge_probe.h"

#include "edge_probe_hook.h"
#include "fiber_manager.h"
#include "ppc_runtime.h"
#include "spm_map_sweep.h"

#include <cstdio>
#include <cstdlib>

bool g_spmEdgeProbe = std::getenv("SPM_EDGE_PROBE") != nullptr;
extern "C" bool spm_pointer_at(float* xy);  // kpad.cpp

namespace {
constexpr int kThreads = 32;
uint32_t g_threads[kThreads] = {};
EdgeProbe::Stack g_stacks[kThreads];
EdgeProbe::Spot g_spot;
thread_local bool t_game = false;  // the host thread the game's own threads take turns on

int Thread() {
    uint32_t guest = Fiber::GuestFiberManager::GetCurrentGuestThread();
    if (guest == 0) guest = 1;  // before the first thread, and the scheduler; 0 marks a free place
    for (int i = 0; i < kThreads; ++i) {
        if (g_threads[i] == guest) return i;
        if (g_threads[i] == 0) {
            g_threads[i] = guest;
            return i;
        }
    }
    return -1;
}
} // namespace

void SpmEdgeProbeEnter(uint32_t address, SpmEdgeProbe& call) {
    if (!t_game || (call.thread = Thread()) < 0) return;
    call.address = address;
    call.at = g_stacks[call.thread].Enter(address);
    if (g_spot.Counting()) call.order = g_spot.Next();
}

void SpmEdgeProbeLeave(const SpmEdgeProbe& call, const uint32_t* r3) {
    EdgeProbe::Stack& stack = g_stacks[call.thread];
    if (g_spot.Counting()) g_spot.Call(stack.Caller(call.at), call.address, call.order, r3 && *r3 != 0);
    stack.Leave(call.at);
}

// Once a frame, from SpmMapSweep::Tick.
void SpmEdgeProbeFrame(CpuContext* cpu) {
    if (!g_spmEdgeProbe) return;
    t_game = true;
    float at[2] = {};
    const bool up = spm_pointer_at(at);
    // A warp from the title has no save behind it, and the game keeps Tippi away until the story brings her.
    static int waiting = 0;
    if (!up && SpmMapSweep::Seq() == 2 && ++waiting % 60 == 0) SpmMapSweep::SetTippi(true);
    if (!g_spot.Frame(up, at[0], at[1])) return;
    static std::FILE* out = std::fopen(std::getenv("SPM_EDGE_PROBE"), "w");
    if (!out) return;
    char place[48] = {};
    SpmMapSweep::CurrentPlace(place, sizeof place);
    std::fprintf(out, "spot %.4f %.4f control %d frames %d %s\n", at[0], at[1], SpmMapSweep::MarioHasControl(cpu),
                 EdgeProbe::kCountFrames, place);
    for (const auto& [who, c] : g_spot.Counted())
        std::fprintf(out, "%08X %08X %u %u %u\n", uint32_t(who >> 32), uint32_t(who), c.count, c.nonzero, c.first);
    std::fflush(out);
}
