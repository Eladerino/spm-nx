#pragma once
// Actors waiting in the wings (the "wings" diag switch, off until a run has confirmed it).
//
// SPM's story scenes were staged for a 4:3 picture: an actor about to enter is parked just past the 4:3 edge, which
// a 16:9 or wider picture shows. While a scene runs, what is drawn past that edge is drawn further out, so that the
// place just past the 4:3 edge lies just past the real one. Only the drawing moves: the actor's position, and all
// that scripts and triggers read, stay the game's own. The move starts at nothing on the 4:3 edge, so an actor that
// walks in does so without a jump.
//
// Positions are across the game's own 16:9 view, -1 to 1. No other header: tools/tests/run_host_tests.sh checks it.

#include <cmath>
#include <cstdint>

namespace StageWings {

constexpr float kStageEdge = 0.75f;   // where a 4:3 picture ends in a 16:9 one
constexpr float kActorHalf = 0.12f;   // half an actor's width, about: how far out the game parks its middle

// Where to draw an actor whose middle is at x. `pictureEdge`: 1 at 16:9, more on a wider picture.
inline float Draw(float x, float pictureEdge) {
    const float out = std::fabs(x) - kStageEdge;
    if (!(out > 0.f)) return x;
    const float reach = pictureEdge + kActorHalf - kStageEdge;  // how far out kActorHalf has to land
    const float moved = kStageEdge + (out < kActorHalf ? out * (reach / kActorHalf) : out + reach - kActorHalf);
    return x < 0.f ? -moved : moved;
}

// Whether, and how far, an actor's drawing moves this frame. People who already stood at the side while the player
// had control belong to the place and stay put. Once the scene ends, the move eases out.
class Stage {
public:
    static constexpr uint32_t kActors = 512, kEaseFrames = 20;

    void Map() {
        for (bool& r : resident_) r = false;
        sinceScene_ = kEaseFrames;
    }
    void Frame(bool playerHasControl) {
        control_ = playerHasControl;
        if (!control_) sinceScene_ = 0;
        else if (sinceScene_ < kEaseFrames) ++sinceScene_;
    }
    float Offset(uint32_t actor, float x, float pictureEdge) {
        if (actor >= kActors) return 0.f;
        const bool aside = std::fabs(x) > kStageEdge;
        if (control_ && sinceScene_ >= kEaseFrames) {
            resident_[actor] = aside;
            return 0.f;
        }
        if (!aside || resident_[actor]) return 0.f;
        return (Draw(x, pictureEdge) - x) * (1.f - static_cast<float>(sinceScene_) / kEaseFrames);
    }

private:
    bool resident_[kActors] = {};
    bool control_ = true;
    uint32_t sinceScene_ = kEaseFrames;
};

} // namespace StageWings
