#pragma once
// How far out Tippi can choose a target on a picture wider than 16:9.
//
// Once a frame func_80246F08 says whether the pointer is on the target her light has found. It refuses a pointer that
// is half the view or more from the middle, across or down, before it looks at the target at all: 0.948 of the way to
// a 16:9 picture's edge. On a wider picture the pointer goes further than that, so things past it light up under her
// pointer and can't be chosen. Here the limit across grows with the picture, and the rest of the test is the game's.
//
// Up to kWidest the wider limit stays inside the looser ones its caller tests afterwards (0.7 and 0.75 of the view),
// so those stay the game's own; past that (about 2.5:1) it grows no further.
//
// No other header: tools/tests/run_host_tests.sh checks it.

#include <cmath>
#include <cstdint>

namespace TippiEdge {

constexpr float kHalf = 0.5f;            // the game's limit, of the view, across and down
constexpr float kNear = 85.33333587646484f;  // how near the target's middle counts as on it
constexpr float kWidest = 1.4f;

// What the game's function reads.
struct Look {
    int32_t kind, id;                     // the target's; no target at kind -1 or id 0
    float x, y;                           // the pointer, eased
    float width, height;                  // of the view, in the pointer's units
    int8_t pointers;                      // the remote's pointer is good when more than 1
    float left, top, right, bottom;       // the box around the target, in the order the game compares it
};

// The limit across for a picture `edge` times as wide as 16:9.
inline float Limit(float edge) { return kHalf * (edge > 1.f ? std::fmin(edge, kWidest) : 1.f); }

inline bool On(const Look& at, float limit) {
    if (at.kind == -1 || at.id == 0) return false;
    if (!(std::fabs(at.x) < at.width * limit) || !(std::fabs(at.y) < at.height * kHalf) || at.pointers <= 1) return false;
    const float dx = at.x - (at.left + at.right) * 0.5f, dy = at.y - (at.top + at.bottom) * 0.5f;
    if (std::sqrt(dx * dx + dy * dy) < kNear) return true;
    return at.left <= at.x && at.x <= at.right && at.top <= at.y && at.y <= at.bottom;
}

// Whether a pointer the game refused is on its target after all: only where the limit across was what refused it.
inline bool Past(const Look& at, float edge) {
    return edge > 1.f && !(std::fabs(at.x) < at.width * kHalf) && On(at, Limit(edge));
}

}  // namespace TippiEdge
