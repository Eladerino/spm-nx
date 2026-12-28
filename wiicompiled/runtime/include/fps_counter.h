#pragma once

#include <cmath>
#include <cstdint>

// What the touch build's FPS counter shows (settings_overlay.cpp DrawFpsNumber): a whole number that holds still
// long enough to read, and a dot that is green at full speed and orange when the game falls behind. Pure, so
// tools/tests/fps_counter_test.cpp covers it.
namespace fps_counter {

struct Readout {
    int shown = -1;     // -1 until the first frames have been timed
    bool slow = false;
    int64_t nextMs = 0;

    // `fps` frames a second reaching the screen, `motion` the ones that moved (the same without frame
    // interpolation), `target` the rate the settings ask for.
    void Update(double fps, double motion, double target, bool timed, int64_t nowMs) {
        if (!timed) {
            *this = {};
            return;
        }
        if (shown >= 0 && nowMs < nextMs) return;
        nextMs = nowMs + 500;
        shown = int(std::lround(std::fmin(std::fmax(fps, 0.0), 999.0)));
        // Two thresholds, so a rate sitting on one doesn't flicker the dot.
        slow = motion < target * (slow ? 0.96 : 0.92);
    }
};

}  // namespace fps_counter
