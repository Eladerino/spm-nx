// Analog movement (omni_move.h): the game side. SpmOmniSampler sits at the top of the translated
// input sampler func_80150128 (switch/scripts/patch-omni.py): the constructor does nothing, and
// the destructor - which runs on the sampler's return, after the game has synthesized, locked and
// masked its pseudo-joystick pair - overwrites the pair with the real stick vector when the omni
// switch is on. Game thread only (marioMain calls the sampler once a frame).
//
// What it takes from the game: MarioWork itself (marioGetPtr's constant, 0x804CD458), the pair at
// +790/+791, and the two words the sampler branches on for flipped controls (+4's top bit, +16's
// 0x10 bit). The lock and mask conditions are not re-derived: a pair the sampler left at (0, 0)
// is its verdict on a locked or axis-masked frame, and OmniMove::Decide leaves it alone.
//
// The vector arrives from VirtualRemote::Sample (player 1's merged intent, published per frame by
// spm_omni_set_move) in the sampler's screen frame: x right, y down, -1..1. It is derived from the
// same frame's input as the buttons the game received; the one exception is padreplay, whose
// recorded samples replace the live ones after Sample has run - omni and padreplay are both
// default-off switches, and combining them is not supported by this prototype.
#include "abi_bridge.h"
#include "memory_access.h"
#include "omni_move.h"
#include "ppc_runtime.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>

struct SpmOmniSampler {  // as patch-omni.py declares it
    explicit SpmOmniSampler(CpuContext* ctx);
    ~SpmOmniSampler();
};

namespace {

constexpr uint32_t kMarioWork = 0x804CD458;  // marioGetPtr (0x801214EC) returns this
constexpr uint32_t kPairX = 790, kPairY = 791;

std::atomic<bool> g_omni{std::getenv("SPM_OMNI") != nullptr};  // (the PC build's way in)
std::atomic<float> g_moveX{0.0f}, g_moveY{0.0f};
std::atomic<bool> g_loggedLive{false};

} // namespace

extern "C" void spm_omni_set(bool on) {
    g_omni.store(on, std::memory_order_relaxed);
    std::fprintf(stderr, "[omni] analog movement %s\n", on ? "on" : "off");
}

extern "C" void spm_omni_set_move(float x, float y) {
    g_moveX.store(x, std::memory_order_relaxed);
    g_moveY.store(y, std::memory_order_relaxed);
}

SpmOmniSampler::SpmOmniSampler(CpuContext*) {}

SpmOmniSampler::~SpmOmniSampler() {
    if (!g_omni.load(std::memory_order_relaxed)) return;
    const OmniMove::Pair want = OmniMove::PseudoJoystick(g_moveX.load(std::memory_order_relaxed),
                                                         g_moveY.load(std::memory_order_relaxed));
    if (!want.active) return;
    if (!Memory::Contains(kMarioWork + kPairX, 2)) return;
    const int curX = static_cast<int8_t>(Memory::Read8(kMarioWork + kPairX));
    const int curY = static_cast<int8_t>(Memory::Read8(kMarioWork + kPairY));
    if (!OmniMove::Decide(true, curX, curY, want)) return;  // locked/masked by the sampler itself
    const OmniMove::Pair out = OmniMove::ForFrame(
        want, OmniMove::FlippedControls(Memory::Read32(kMarioWork + 4), Memory::Read32(kMarioWork + 16)));
    Memory::Write8(kMarioWork + kPairX, static_cast<uint8_t>(static_cast<int8_t>(out.x)));
    Memory::Write8(kMarioWork + kPairY, static_cast<uint8_t>(static_cast<int8_t>(out.y)));
    if (!g_loggedLive.exchange(true, std::memory_order_relaxed))
        std::fprintf(stderr, "[omni] the stick is steering: pair (%d, %d) over the buttons' (%d, %d)\n",
                     out.x, out.y, curX, curY);
}
