#pragma once

#include <cmath>
#include <cstdint>

// The choice half of the L3/R3 radial (settings_overlay.cpp), kept free of
// SDL, ImGui and guest memory so a host test can cover it
// (switch/tests/quick_cycle_test.cpp). Entry 0 sits at the top and the rest
// run clockwise, the same order the discs are drawn in. Stick coordinates
// are SDL's: +x right, +y down, about -1..1.
namespace SpmRadial {

inline constexpr float kRecentreRadius = 0.25f;
inline constexpr float kAimRadius = 0.45f;
inline constexpr int64_t kTimeoutMs = 8000;

// The entry a stick direction points at, or -1 inside the aim deadzone.
// Boundaries sit halfway between neighbouring discs.
inline int IndexForStick(int count, float x, float y) {
    if (count <= 0 || x * x + y * y < kAimRadius * kAimRadius) return -1;
    constexpr float kPi = 3.14159265358979323846f;
    float angle = std::atan2(x, -y);  // 0 at the top, clockwise
    if (angle < 0.0f) angle += 2.0f * kPi;
    const int index = int(angle / (2.0f * kPi) * float(count) + 0.5f);
    return index % count;
}

struct Selector {
    bool open = false;
    int count = 0;
    int highlighted = 0;
    bool stickArmed = false;
    int64_t lastInputMs = 0;

    void Open(int entries, int current, int64_t nowMs) {
        open = entries > 0;
        count = entries > 0 ? entries : 0;
        highlighted = count > 0 && current >= 0 && current < count ? current : 0;
        // A click made while moving must not preselect whatever direction
        // the stick happened to be held in: the angle counts only after
        // the stick has been seen centred once.
        stickArmed = false;
        lastInputMs = nowMs;
    }

    // One stick sample. Returns true when the highlight moved. A centred
    // sample arms the stick; a deflected one after that aims, and holding
    // an aim counts as input for the timeout even on the same disc.
    bool Aim(float x, float y, int64_t nowMs) {
        if (!open) return false;
        if (!stickArmed) {
            stickArmed = x * x + y * y <= kRecentreRadius * kRecentreRadius;
            return false;
        }
        const int index = IndexForStick(count, x, y);
        if (index < 0) return false;
        lastInputMs = nowMs;
        const bool moved = index != highlighted;
        highlighted = index;
        return moved;
    }

    void Step(int direction, int64_t nowMs) {
        if (!open || count <= 0 || direction == 0) return;
        highlighted = (highlighted + (direction > 0 ? 1 : count - 1)) % count;
        lastInputMs = nowMs;
    }

    bool TimedOut(int64_t nowMs) const { return open && nowMs - lastInputMs >= kTimeoutMs; }

    void Cancel() { open = false; }

    // The confirmed entry, closing the selector; -1 when it was not open.
    int Confirm() {
        if (!open) return -1;
        open = false;
        return highlighted;
    }
};

}  // namespace SpmRadial
