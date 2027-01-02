#pragma once

#include <cstdint>

// A controller's Minus on a phone: a short press is Minus, holding it opens Options, as the
// Switch's gamepad shim does it (switch/sdl3_shim/sdl3_shim_gamepad.c). A press says nothing until
// it proves short or long, so the hold never also presses Minus in the game. No SDL or game
// headers, so a host test covers it (tests/minus_gate_tests.cpp).
struct SpmMinusGate {
    static constexpr uint64_t kHoldMs = 500, kTapMs = 50;  // a tap is held for the game this long

    // Once per read. True while the game should see Minus held; `opened` is set on the one read
    // where the hold is long enough.
    bool Read(bool down, uint64_t nowMs, bool& opened) {
        opened = false;
        if (down) {
            if (!down_) {
                down_ = true;
                spent_ = false;
                since_ = nowMs;
            } else if (!spent_ && nowMs - since_ >= kHoldMs) {
                spent_ = opened = true;
            }
        } else if (down_) {
            down_ = false;
            if (!spent_) tapUntil_ = nowMs + kTapMs;
        }
        return nowMs < tapUntil_;
    }

private:
    bool down_ = false, spent_ = false;
    uint64_t since_ = 0, tapUntil_ = 0;
};
