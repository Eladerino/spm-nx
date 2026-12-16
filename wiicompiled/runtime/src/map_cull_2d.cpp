// The 2D exact map cull (mapcull2d.h; Switch diag switch "mapcull2d",
// default off). Clean extraction of the Dec 12 instrument-stack cull: the
// pure decision and classifier are verbatim, and none of the census,
// callback-table or null-diagnostic hooks or tax come with it.
//
// patch-mapcull2d.py wraps dispDraw's single indirect draw-callback call in
// the copied generated tree with SpmMapCull2dSkip. Off, that is one relaxed
// atomic load per registered draw callback and the callback runs exactly as
// unpatched. On, only the USA map-object callback is considered (the USA
// address never matches PAL), guest memory is read on the guest thread, and
// every such call is counted culled or kept by reason. The counts print as
// the [mapcull2d] line at each perftimer window close, so a run that needs
// the engagement witness must have perftimer on; with it off there are no
// windows and no line. No per-frame or per-event printing.
#include "mapcull2d.h"
#include "memory_access.h"

#include <dolphin/gx/GXAurora.h> // AuroraSetPerfWindowHook

#include <atomic>
#include <cstdint>
#include <cstdio>

namespace {

std::atomic<bool> g_mapCull2d{false};
std::atomic<uint64_t> g_mapCull2dCounts[MapCull2d::kReasonCount]{};
std::atomic<uint64_t> g_mapCull2dPlanar{0}; // shadow count of culled

void PrintMapCull2dWindow(uint64_t firstFrame, uint64_t lastFrame) {
    const uint64_t presents = lastFrame - firstFrame + 1;
    uint64_t c[MapCull2d::kReasonCount], total = 0;
    for (int i = 0; i < MapCull2d::kReasonCount; ++i) {
        c[i] = g_mapCull2dCounts[i].exchange(0, std::memory_order_relaxed);
        total += c[i];
    }
    const uint64_t planar = g_mapCull2dPlanar.exchange(0, std::memory_order_relaxed);
    if (total == 0 || presents == 0) return;
    const auto f = [presents](uint64_t n) {
        return static_cast<double>(n) / static_cast<double>(presents);
    };
    std::fprintf(stderr,
                 "[mapcull2d] frames %llu-%llu total=%.2f/f culled=%.2f/f planarculled=%.2f/f "
                 "onscreen=%.2f/f borderline=%.2f/f not2d=%.2f/f offscreenid=%.2f/f "
                 "scissor=%.2f/f bad=%.2f/f state140=%.2f/f flags=%.2f/f\n",
                 static_cast<unsigned long long>(firstFrame),
                 static_cast<unsigned long long>(lastFrame), f(total),
                 f(c[MapCull2d::kCulled]), f(planar), f(c[MapCull2d::kOnscreen]),
                 f(c[MapCull2d::kBorderline]), f(c[MapCull2d::kNot2d]),
                 f(c[MapCull2d::kOffscreenId]), f(c[MapCull2d::kScissor]),
                 f(c[MapCull2d::kBad]), f(c[MapCull2d::kState140]),
                 f(c[MapCull2d::kFlags]));
}

// Window hooks chain (up to four distinct functions): the runtime calls
// dispatcher and the Switch A/B alternator are the others today.
[[maybe_unused]] const bool g_mapCull2dHookSet =
    (AuroraSetPerfWindowHook(&PrintMapCull2dWindow), true);

} // namespace

extern "C" void spm_mapcull2d_set(bool enabled) {
    g_mapCull2d.store(enabled, std::memory_order_relaxed);
}

// Called by the patched dispDraw before its indirect callback call. True
// skips the callback. Reads guest memory only while on and only for the USA
// map-object target, on the guest thread; offsets are the census-verified
// ones from the Dec 11 source audit. The decision itself is mapcull2d.h.
extern "C" bool SpmMapCull2dSkip(uint32_t target, uint32_t camId, uint32_t param, uint32_t entry) {
    if (!g_mapCull2d.load(std::memory_order_relaxed)) return false;
    if (target != 0x8008539Cu) return false;
    using namespace MemoryInline;
    const uint32_t obj = param;
    const uint32_t joint = obj ? FlatRead32(obj + 0x0Cu) : 0;
    const uint32_t cam = camId < 16 ? FlatRead32(0x804C8580u + camId * 4u) : 0;
    MapCull2d::Pre p;
    p.obj = obj != 0; p.joint = joint != 0; p.cam = cam != 0; p.entry = entry != 0;
    p.camId = camId;
    if (cam) { p.projType = FlatRead32(cam + 0x158u); p.in3d = FlatRead16(cam + 0xAu); }
    if (obj) {
        p.offscreenId = static_cast<int16_t>(FlatRead16(obj + 0xE8u));
        p.flag0 = FlatRead32(obj); p.flag4 = FlatRead32(obj + 4u);
        p.state140 = FlatRead32(obj + 0x140u);
    }
    if (entry) p.scissorId = FlatRead8(entry + 2u);
    if (joint) p.parts = static_cast<int32_t>(FlatRead32(joint + 0x5Cu));
    if (obj && (p.flag0 & 0x80u) && p.parts > 0 && p.parts <= 8) {
        for (int i = 0; i < p.parts; ++i) {
            const uint32_t buf = FlatRead32(obj + 0x100u + i * 4u);
            const uint32_t sz = FlatRead32(obj + 0x120u + i * 4u);
            if (!buf || sz > 0x100000u) p.dlValid = false; // census rule; zero size allowed
        }
    }
    int reason = MapCull2d::Precheck(p);
    bool planar = false;
    if (reason < 0) {
        float mn[3], mx[3], model[12], view[12], proj[16];
        for (int i = 0; i < 3; ++i) {
            mn[i] = FlatReadFloat32(joint + 0x3Cu + i * 4u);
            mx[i] = FlatReadFloat32(joint + 0x48u + i * 4u);
        }
        for (int i = 0; i < 12; ++i) {
            model[i] = FlatReadFloat32(obj + 0x28u + i * 4u);
            view[i] = FlatReadFloat32(cam + 0x54u + i * 4u);
        }
        for (int i = 0; i < 16; ++i) proj[i] = FlatReadFloat32(cam + 0x94u + i * 4u);
        const MapCull2d::FinalResult r = MapCull2d::Final(mn, mx, model, view, proj);
        reason = r.reason; planar = r.planar;
    }
    g_mapCull2dCounts[reason].fetch_add(1, std::memory_order_relaxed);
    if (reason == MapCull2d::kCulled && planar)
        g_mapCull2dPlanar.fetch_add(1, std::memory_order_relaxed);
    return reason == MapCull2d::kCulled;
}
