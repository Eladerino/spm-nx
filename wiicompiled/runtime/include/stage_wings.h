#pragma once
// Actors waiting in the wings (the "wings" switch, on in the touch build, off elsewhere).
//
// SPM's story scenes were staged for a narrower picture: an actor about to enter is parked just past the 4:3 edge,
// which a 16:9 or wider picture shows. What waits there is drawn further out, so that the place just past the 4:3
// edge lies just past the real one. Only the drawing moves: the actor's position, and all that scripts and triggers
// read, stay the game's own. The move is nothing on the 4:3 edge, so an actor that walks in does so without a jump.
//
// Who waits, and who simply stands at the side? People at the side belong to the place when they were there on
// arrival, when the player had control, or when the camera travelled to them. Someone who turns up past the edge
// later in a scene, in front of a camera that stands still, or walks off that way, is in the wings. The maps whose
// scene starts on arrival are named (StagedFromTheStart). When the camera sets off or the scene ends, the actor
// goes back to its own place.
//
// Tippi takes control from the player too, with the camera standing, and the pieces of the circle around her light are
// drawn like actors: they passed the edge, were taken for waiting ones and sprang outward. So when control goes while
// the pointer is up, that is her and not a scene, until the player has it back (her words come with the pointer gone).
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

// Mario's house, in the prologue: the scene is on from the map's first frame, with six actors at 1.03 to either side
// (the PC survey of Dec 28).
inline bool StagedFromTheStart(const char* map) {
    return map && map[0] == 'a' && map[1] == 'a' && map[2] == '1' && map[3] == '_';
}

enum class Camera : uint8_t { Still, Moving, Cut };

// Tells a camera that stands from one that travels or cuts, from how far one point of the scene shifts across the
// view. A slow pan adds up against the last reference; a shake that swings back does not.
class CameraWatch {
public:
    static constexpr uint32_t kStillFrames = 30;
    static constexpr float kStep = 0.02f, kCut = 0.5f;

    // `now` and `before`: the same point through the camera as it is and as it was at the reference. Once a frame.
    Camera Frame(float now, float before, bool& takeReference) {
        const float shift = std::fabs(now - before);
        takeReference = !(shift <= kStep);
        if (!(shift <= kCut)) {
            still_ = kStillFrames;
            return Camera::Cut;
        }
        if (takeReference) still_ = 0;
        else if (still_ < kStillFrames) ++still_;
        return still_ >= kStillFrames ? Camera::Still : Camera::Moving;
    }

private:
    uint32_t still_ = kStillFrames;
};

class Stage {
public:
    static constexpr uint32_t kActors = 512, kEaseFrames = 24, kArrivalFrames = 30, kForgetFrames = 30,
                              kPointerFrames = 30;
    enum class Part : uint8_t { New, Onstage, Belongs, Waiting };

    void Map() {
        Cut();
        control_ = tippi_ = false;
    }
    void Frame(bool playerHasControl, bool stagedFromTheStart, bool pointerUp = false) {
        if (pointerUp) sincePointer_ = 0;
        else if (sincePointer_ <= kPointerFrames) ++sincePointer_;
        if (playerHasControl) tippi_ = false;
        else if (control_ && sincePointer_ <= kPointerFrames) tippi_ = true;
        control_ = playerHasControl;
        staged_ = stagedFromTheStart;
        ++frame_;
        if (sinceArrival_ < kArrivalFrames) ++sinceArrival_;
    }
    void Cut() {  // another shot: whoever is in it is where it was framed
        for (Actor& a : actors_) a = {};
        sinceArrival_ = 0;
    }
    bool Tippi() const { return tippi_; }

    // How far to move the drawing of an actor whose middle is at x. Any number of times a frame.
    float Offset(uint32_t actor, float x, float pictureEdge, Camera camera) {
        if (actor >= kActors) return 0.f;
        Actor& a = actors_[actor];
        if (a.part != Part::New && frame_ - a.frame > kForgetFrames) a = {};
        if (a.part == Part::New || a.frame != frame_) {
            Step(a, x, pictureEdge, camera == Camera::Still);
            a.frame = frame_;
            a.x = x;
        }
        return a.out > 0.f ? (Draw(x, pictureEdge) - x) * a.out * a.out * (3.f - 2.f * a.out) : 0.f;
    }
    Part PartOf(uint32_t actor) const { return actor < kActors ? actors_[actor].part : Part::New; }

private:
    struct Actor {
        Part part = Part::New;
        float out = 0.f;  // how much of the move applies, 0 to 1
        float x = 0.f;
        uint32_t frame = 0;
    };

    void Step(Actor& a, float x, float pictureEdge, bool still) {
        const bool scene = !control_ && !tippi_ && still;
        if (!(std::fabs(x) > kStageEdge)) {
            a.part = Part::Onstage;
            a.out = 0.f;
            return;
        }
        const bool entersNow = a.part == Part::New && (staged_ || sinceArrival_ >= kArrivalFrames);
        const bool placedNow = a.part == Part::Belongs && std::fabs(x - a.x) > 0.5f;  // a script put it there
        if (scene && (a.part == Part::Onstage || entersNow || placedNow)) {
            a.part = Part::Waiting;
            a.out = 1.f;
        } else if (a.part != Part::Waiting || !scene) {
            // Out of the picture either way: nobody sees it go back.
            if (std::fabs(x) - kActorHalf > pictureEdge) a.out = 0.f;
            a.part = Part::Belongs;
            a.out = std::fmax(0.f, a.out - 1.f / static_cast<float>(kEaseFrames));
        }
    }

    Actor actors_[kActors] = {};
    bool control_ = false, staged_ = false, tippi_ = false;
    uint32_t frame_ = 0, sinceArrival_ = 0, sincePointer_ = kPointerFrames + 1;
};

} // namespace StageWings
