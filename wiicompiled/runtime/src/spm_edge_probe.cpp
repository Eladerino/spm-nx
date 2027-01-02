// The game side of edge_probe.h: which guest thread is running, the pointer the game read, and the file it all goes to.
#include "edge_probe.h"

#include "abi_bridge.h"
#include "edge_probe_hook.h"
#include "fiber_manager.h"
#include "memory_access.h"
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
EdgeProbe::Watch g_watch;
const uint8_t* g_watched = nullptr;  // Tippi's work memory, while the pointer is up
thread_local bool t_game = false;  // the host thread the game's own threads take turns on

int ThreadSlot() {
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
    if (!t_game || (call.thread = ThreadSlot()) < 0) return;
    call.address = address;
    call.at = g_stacks[call.thread].Enter(address);
    if (g_watched) g_watch.Look(g_watched, g_stacks[call.thread].Caller(call.at));
    if (g_spot.Counting()) call.order = g_spot.Next();
}

void SpmEdgeProbeLeave(const SpmEdgeProbe& call, const uint32_t* r3) {
    EdgeProbe::Stack& stack = g_stacks[call.thread];
    if (g_watched) g_watch.Look(g_watched, call.address);
    if (g_spot.Counting()) g_spot.Call(stack.Caller(call.at), call.address, call.order, r3 && *r3 != 0);
    stack.Leave(call.at);
}

static void Write(CpuContext* cpu, const float* at, bool watched) {
    static std::FILE* out = std::fopen(std::getenv("SPM_EDGE_PROBE"), "w");
    if (!out) return;
    char place[48] = {};
    SpmMapSweep::CurrentPlace(place, sizeof place);
    CpuContext call = *cpu;
    InvokeIndirectCpu(0x801214EC, &call);  // marioGetPtr
    const uint32_t mario = call.gpr[3];
    std::fprintf(out, "spot %.4f %.4f control %d frames %d mario %.1f %s\n", at[0], at[1], SpmMapSweep::MarioHasControl(cpu),
                 EdgeProbe::kCountFrames, Memory::Contains(mario, 0x70) ? Memory::ReadFloat32(mario + 0x5C) : 0.f, place);
    for (const auto& [who, c] : g_spot.Counted())
        std::fprintf(out, "%08X %08X %u %u %u\n", uint32_t(who >> 32), uint32_t(who), c.count, c.nonzero, c.first);
    if (watched) {
        for (const auto& [what, count] : g_watch.Changes())
            std::fprintf(out, "write %08X %03X %s %u\n", uint32_t(what >> 32), uint32_t(what) & 0xFFCu,
                         (what & 3) == EdgeProbe::Watch::kSet ? "sets" : (what & 3) == EdgeProbe::Watch::kCleared ? "clears" : "changes", count);
        for (uint32_t word = 0; word < EdgeProbe::kWatchBytes; word += 4)
            if (g_watch.Holds(word)) std::fprintf(out, "holds %03X\n", word);
    }
    std::fflush(out);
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
    const bool counted = g_spot.Frame(up, at[0], at[1]);
    g_watched = nullptr;
    if (!up || !cpu) return;
    CpuContext call = *cpu;
    InvokeIndirectCpu(0x8011EFD0, &call);  // guideGetWork
    const uint32_t guide = call.gpr[3];
    const uint8_t* work = MemoryInline::GetPointerFast(guide, EdgeProbe::kWatchBytes);
    if (counted) Write(cpu, at, work != nullptr);
    if (work && g_spot.Arrived()) g_watch.Start(work);
    g_watched = work;
}
