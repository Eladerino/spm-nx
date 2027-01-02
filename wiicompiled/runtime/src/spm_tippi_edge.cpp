// The game side of tippi_edge.h. SpmTippiEdge sits at the top of the translated func_80246F08
// (switch/scripts/patch-tippi-edge.py): the function runs as it is, and where it answered no because of its limit
// across alone, the answer becomes yes. It hands back that answer and writes nothing, so nothing else has to change.
// At 16:9 and 4:3 the destructor returns at once.
#include "abi_bridge.h"
#include "memory_access.h"
#include "ppc_runtime.h"
#include "tippi_edge.h"

#include <cstdio>

extern "C" {
float aurora_spm_picture_edge();
bool aurora_spm_widen_log_on();
}

struct SpmTippiEdge {  // as patch-tippi-edge.py declares it, member and all
    explicit SpmTippiEdge(CpuContext* ctx);
    ~SpmTippiEdge();
    CpuContext* ctx_;
};

namespace {

// The words that point at the pointer's work, the remote's, the picture's size, and the twelfth camera.
constexpr uint32_t kWork = 0x8056D1E0, kRemote = 0x8056D1B8, kPicture = 0x8056D198, kCamera = 0x804C8580 + 11 * 4;

bool Read(TippiEdge::Look& at) {
    uint32_t work = 0, remote = 0, picture = 0, camera = 0;
    if (!Memory::TryRead32(kWork, work) || !Memory::TryRead32(kRemote, remote) || !Memory::TryRead32(kPicture, picture) ||
        !Memory::TryRead32(kCamera, camera))
        return false;
    if (!Memory::Contains(work, 1180) || !Memory::Contains(remote, 203) || !Memory::Contains(picture, 28) || !Memory::Contains(camera, 400))
        return false;
    at.id = int32_t(Memory::Read32(work + 1088));
    at.kind = int32_t(Memory::Read32(work + 1092));
    at.left = Memory::ReadFloat32(work + 1096);
    at.top = Memory::ReadFloat32(work + 1100);
    at.right = Memory::ReadFloat32(work + 1108);
    at.bottom = Memory::ReadFloat32(work + 1112);
    at.x = Memory::ReadFloat32(work + 1172);
    at.y = Memory::ReadFloat32(work + 1176);
    at.pointers = int8_t(Memory::Read8(remote + 202));
    at.height = float(Memory::Read16(picture + 26));
    at.width = at.height * Memory::ReadFloat32(camera + 396);
    return true;
}

} // namespace

SpmTippiEdge::SpmTippiEdge(CpuContext* ctx) : ctx_(ctx) {}

SpmTippiEdge::~SpmTippiEdge() {
    static bool past = false;  // for the log
    const float edge = aurora_spm_picture_edge();
    if (!(edge > 1.f)) return;
    TippiEdge::Look at{};
    const bool on = ctx_->gpr[3] == 0 && Read(at) && TippiEdge::Past(at, edge);
    if (on) ctx_->gpr[3] = 1;
    if (on && !past && aurora_spm_widen_log_on())
        std::fprintf(stderr, "[tippi] a target past the 16:9 limit: kind %d, pointer %.4f %.4f of the view, limit %.4f\n", at.kind,
                     at.x / at.width, at.y / at.height, TippiEdge::Limit(edge));
    past = on;
}
