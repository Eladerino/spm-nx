#pragma once
// Pure keep/cull decision for the 2D exact map cull (mapcull2d, default
// off). Only a USA 0x8008539C mapDispMapObj call on camera 5 with an
// orthographic, not-in-3D pass projection can cull, and only when the
// joint AABB is same-plane provably offscreen at NDC margin 0.1
// (vis_classifier.h, the census classifier verbatim). Everything else is
// kept, with the reason counted. Conservative keep-list from the source
// audit of _mapDispMapObj 0x800849F4 / mapDisp 0x800863E8:
//   - offscreenId != -1 (EFB-copy region tracking), nonzero scissorId;
//   - null obj/joint/camera/entry, part count outside 1..8, invalid DL
//     buffers, non-finite/inverted bounds or matrices, point boxes;
//   - obj+0x140 nonzero (the draw epilogue resets TEV indirect stages);
//   - non-DL objects (full material/light/TEV setup), flag0 hide/group/
//     group-child/0x400/coplanar 0x800/gxBbox 0x4000, flag4 0x4000 or
//     0x200000.
// Planar AABBs are normal paper scenery and stay eligible. Group,
// offscreen and bbox map callbacks are different targets and never reach
// this decision. Bounds validity for non-flag0&2 objects is not proven by
// this header: the game frustum-tests the same joint AABB only for
// flag0&2, so the toggle stays default-off until flight captures and
// motion validation say otherwise.
#include "vis_classifier.h"
#include <cstdint>
namespace MapCull2d {
enum Reason {
    kCulled = 0, kOnscreen, kBorderline, kNot2d, kOffscreenId,
    kScissor, kBad, kState140, kFlags, kReasonCount
};
struct Pre {
    bool obj = false, joint = false, cam = false, entry = false;
    uint32_t camId = 0, projType = 0, in3d = 0;
    int offscreenId = -1, scissorId = 0, parts = 0;
    uint32_t flag0 = 0, flag4 = 0, state140 = 0;
    bool dlValid = true;
};
// -1 = eligible so far, read bounds/matrices and call Final.
inline int Precheck(const Pre& p) {
    if (!p.obj || !p.joint || !p.cam || !p.entry) return kBad;
    if (p.camId != 5 || p.projType != 1 || p.in3d != 0) return kNot2d;
    if (p.offscreenId != -1) return kOffscreenId;
    if (p.scissorId != 0) return kScissor;
    if (p.parts <= 0 || p.parts > 8) return kBad;
    if (p.state140 != 0) return kState140;
    if (!(p.flag0 & 0x80u) ||
        (p.flag0 & (0x1u | 0x10u | 0x20u | 0x400u | 0x800u | 0x4000u)) ||
        (p.flag4 & (0x4000u | 0x200000u)))
        return kFlags;
    if (!p.dlValid) return kBad;
    return -1;
}
struct FinalResult { int reason; bool planar; };
inline FinalResult Final(const float mn[3], const float mx[3], const float model[12],
                         const float view[12], const float proj[16]) {
    int flat = 0;
    for (int i = 0; i < 3; ++i) flat += mn[i] == mx[i];
    // Orthographic only (Precheck): perspective=false, so no behind cull
    // and a non-positive w is borderline, never culled.
    const VisCensus::Result r = VisCensus::Classify(mn, mx, model, view, proj, false);
    if (r.cls < 0 || flat == 3) return {kBad, flat > 0};
    if (r.cls == 1 && r.m01) return {kCulled, flat > 0};
    return {r.cls == 2 ? kBorderline : kOnscreen, flat > 0};
}
} // namespace MapCull2d
