// Actors waiting past the 4:3 edge (stage_wings.h): the game side. SpmStageActor sits at the top of the translated
// animPoseDrawMtx (switch/scripts/patch-stage-wings.py), which draws every paper actor. The wings switch moves what
// waits past the edge out of the picture; widelog only says who stands there ("[actor]" lines). Game thread only.
//
// What it takes from the game: r3 the pose, r4 the 3x4 matrix it is drawn with, camGetCurPtr's camera (view at 0x54,
// projection at 0x94, its type at 0x158: the 2D map cull's audited offsets), and who has control. The matrix is in
// the world: in the PC survey of Dec 28 six actors in Mario's house came out at 1.03 on either side when read that
// way, and behind the camera when read as camera space.
#include "abi_bridge.h"
#include "memory_access.h"
#include "ppc_runtime.h"
#include "spm_map_sweep.h"
#include "stage_wings.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" {
bool aurora_spm_widen_log_on();
bool spm_pointer_up();  // kpad.cpp
float aurora_spm_picture_edge();  // the picture's edge across the game's 16:9 view: 1, or more on a wider screen
}

struct SpmStageActor {  // as patch-stage-wings.py declares it
    explicit SpmStageActor(CpuContext* ctx);
    ~SpmStageActor();
    uint32_t matrix = 0;
    uint32_t kept[3] = {};
};

namespace {

constexpr uint32_t kCamGetCurPtr = 0x80055A20;
std::atomic<bool> g_wings{std::getenv("SPM_WINGS") != nullptr};  // (the PC build's way in)
StageWings::Stage g_stage;
bool g_inMap = false, g_control = true;
uint32_t g_frame = 0;
struct Watched {  // the game draws through more than one 16:9 camera
    uint32_t camera = 0, frame = 0;
    bool flat = false;
    float view[12] = {}, proj[16] = {};
    StageWings::CameraWatch watch;
    StageWings::Camera state = StageWings::Camera::Still;
};
Watched g_watched[4];
int g_depth = 0;  // a pose can draw another one linked to it, with the matrix already moved

bool Floats(uint32_t at, float* out, int count) {
    if (at < 0x80000000u || !Memory::Contains(at, uint32_t(count) * 4)) return false;
    for (int i = 0; i < count; ++i)
        if (!std::isfinite(out[i] = Memory::ReadFloat32(at + uint32_t(i) * 4))) return false;
    return true;
}

// Across the 16:9 view, for a point in front of the camera; `w` is what a step of 1 there costs in camera space.
bool Across(const float proj[16], bool flat, const float eye[3], float& x, float& w) {
    w = flat ? 1.f : -eye[2];
    if (!(w > 1e-3f) || !(proj[0] > 1e-6f)) return false;
    x = (proj[0] * eye[0] + proj[flat ? 3 : 2] * (flat ? 1.f : eye[2])) / w;
    return std::isfinite(x);
}

// Whether this camera stands, travels or has cut, judged once a frame by where the point `at` comes out.
StageWings::Camera Judge(uint32_t camera, const float view[12], const float proj[16], bool flat, const float at[3], float x) {
    Watched* slot = nullptr;
    for (Watched& w : g_watched)
        if (w.camera == camera) slot = &w;
    if (!slot) {
        slot = &g_watched[0];
        for (Watched& w : g_watched)
            if (w.frame < slot->frame) slot = &w;
        *slot = {};
        slot->camera = camera;
    } else if (slot->frame == g_frame) {
        return slot->state;
    } else {
        float eye[3], before = 1e9f, unused = 1.f;
        for (int i = 0; i < 3; ++i)
            eye[i] = slot->view[i * 4] * at[0] + slot->view[i * 4 + 1] * at[1] + slot->view[i * 4 + 2] * at[2] + slot->view[i * 4 + 3];
        if (!Across(slot->proj, slot->flat, eye, before, unused)) before = 1e9f;
        bool takeReference = false;
        slot->state = slot->watch.Frame(x, before, takeReference);
        if (slot->state == StageWings::Camera::Cut) g_stage.Cut();
        if (!takeReference) {
            slot->frame = g_frame;
            return slot->state;
        }
    }
    slot->frame = g_frame;
    slot->flat = flat;
    std::memcpy(slot->view, view, sizeof slot->view);
    std::memcpy(slot->proj, proj, sizeof slot->proj);
    return slot->state;
}

void Log(uint32_t pose, float x, float seen, float move, StageWings::Camera camera) {
    static char last[64][48] = {};  // one line per pose and tenth of the view it stands in
    static constexpr const char* kParts[] = {"new", "on stage", "belongs", "waiting"};
    static constexpr const char* kCameras[] = {"still", "moving", "cut"};
    const char* part = kParts[static_cast<int>(g_stage.PartOf(pose))];
    char line[48];
    std::snprintf(line, sizeof line, "%u %.1f %.1f %d %s", pose, x, seen, move != 0.f, part);
    char* slot = last[pose % 64];
    if (std::strcmp(slot, line) == 0) return;
    std::memcpy(slot, line, sizeof line);
    char place[48] = {};
    SpmMapSweep::CurrentPlace(place, sizeof place);
    std::fprintf(stderr, "[actor] %s pose %u at %.2f (%.2f if the matrix is in camera space) control %d moved %.2f, %s, camera %s, frame %u\n",
                 place, pose, x, seen, g_control, move, part, kCameras[static_cast<int>(camera)], g_frame);
}

} // namespace

// Once a frame, from SpmMapSweep::Tick.
void SpmStageWingsFrame(CpuContext* cpu) {
    if (!g_wings.load(std::memory_order_relaxed) && !aurora_spm_widen_log_on()) return;
    const bool inMap = cpu && SpmMapSweep::Seq() == 2;
    if (inMap && !g_inMap) {
        g_stage.Map();
        for (Watched& w : g_watched) w = {};
    }
    g_inMap = inMap;
    ++g_frame;
    g_control = !inMap || SpmMapSweep::MarioHasControl(cpu);
    char place[48] = {};
    if (inMap && !g_control) SpmMapSweep::CurrentPlace(place, sizeof place);
    const bool tippi = g_stage.Tippi();
    g_stage.Frame(g_control, StageWings::StagedFromTheStart(place), inMap && spm_pointer_up());
    if (aurora_spm_widen_log_on() && g_stage.Tippi() != tippi)
        std::fprintf(stderr, "[actor] Tippi %s, frame %u\n", tippi ? "away: control is back" : "out: nobody waits", g_frame);
}

extern "C" void spm_stage_wings_set(bool on) { g_wings.store(on, std::memory_order_relaxed); }

SpmStageActor::SpmStageActor(CpuContext* ctx) {
    const bool on = g_wings.load(std::memory_order_relaxed);
    if (g_depth++ != 0 || !g_inMap || !(on || aurora_spm_widen_log_on())) return;
    const uint32_t pose = ctx->gpr[3], at = ctx->gpr[4];
    float m[12], view[12], proj[16];
    if (!Floats(at, m, 12)) return;
    CpuContext call = *ctx;
    InvokeIndirectCpu(kCamGetCurPtr, &call);
    const uint32_t camera = call.gpr[3];
    if (!Memory::Contains(camera, 0x15C) || !Floats(camera + 0x54, view, 12) || !Floats(camera + 0x94, proj, 16)) return;
    const bool flat = Memory::Read32(camera + 0x158) == 1;
    const float aspect = proj[0] > 1e-6f ? proj[5] / proj[0] : 0.f;
    if (!(aspect > 1.68f && aspect < 1.88f)) return;  // the game's 16:9 cameras: not the HUD, menus or effects
    float eye[3], x = 0.f, w = 1.f, seen = 0.f, unused = 1.f;
    for (int i = 0; i < 3; ++i) eye[i] = view[i * 4] * m[3] + view[i * 4 + 1] * m[7] + view[i * 4 + 2] * m[11] + view[i * 4 + 3];
    if (!Across(proj, flat, eye, x, w)) return;
    const float middle[3] = {m[3], m[7], m[11]};
    if (!Across(proj, flat, middle, seen, unused)) seen = 0.f;
    const StageWings::Camera state = Judge(camera, view, proj, flat, middle, x);
    const float move = std::fabs(x) < 3.f ? g_stage.Offset(pose, x, aurora_spm_picture_edge(), state) : 0.f;
    if (aurora_spm_widen_log_on() && !g_stage.Tippi() && std::fabs(x) > 0.7f && std::fabs(x) < 1.6f) Log(pose, x, seen, on ? move : 0.f, state);
    if (!on || move == 0.f) return;
    matrix = at;
    const float step = move * w / proj[0];  // along the camera's own right, in the world
    for (uint32_t i = 0; i < 3; ++i) {
        const uint32_t cell = at + (i * 4 + 3) * 4;
        kept[i] = Memory::Read32(cell);
        Memory::WriteFloat32(cell, m[i * 4 + 3] + view[i] * step);
    }
}

SpmStageActor::~SpmStageActor() {
    --g_depth;
    if (matrix == 0) return;
    for (uint32_t i = 0; i < 3; ++i) Memory::Write32(matrix + (i * 4 + 3) * 4, kept[i]);
}
