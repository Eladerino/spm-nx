#pragma once

// Gyro aiming for Tippi's pointer (issue #13). Pure, so the host test in
// switch/tests/gyro_aim_test.cpp can drive it without a guest or libnx.
//
// The gyro only steers a pointer that is already up; it never brings one up.
// A pointer on screen freezes Mario (virtual_remote.cpp, UpdatePointer), and a
// handheld console is never perfectly still, so a gyro that could summon Tippi
// would stop him every time the player shifted their grip. The right stick or
// the touchscreen brings the pointer up, as before, and the gyro then aims it.

#include <cmath>

namespace SpmGyroAim {

// The menu row's steps: Off, Low, Med, High.
constexpr int kLevelCount = 4;

// Half-screens of pointer travel per radian the controller turns. Med moves
// the pointer from the centre to the edge in about 15 degrees, close to how
// far a Wii Remote turns across a TV from a couch.
inline float Gain(int level) {
    switch (level) {
    case 1: return 2.5f;
    case 2: return 4.0f;
    case 3: return 6.0f;
    default: return 0.0f;
    }
}

// Below this the reading is sensor noise and hand tremor, so the pointer holds
// still instead of creeping. Switch IMUs idle at a few hundredths of a rad/s.
constexpr float kNoiseRadPerSec = 0.03f;
// At or above this the turn is deliberate aiming, and it keeps the pointer up
// the same way stick input does. Between the two the pointer still moves but
// is allowed to time out, so a console held roughly still lets Tippi go.
constexpr float kKeepAliveRadPerSec = 0.15f;

struct Step {
    float dx = 0.0f;  // pointer units, +x right
    float dy = 0.0f;  // pointer units, +y down (KPAD pos)
    bool keepAlive = false;
};

// gyro is SDL's gamepad frame in rad/s: +x right, +y up, +z toward the player,
// each a right-handed (counter-clockwise) rotation about its axis. Pitching the
// controller's far end up is +x; turning it to the left is +y. Roll (z) is not
// used: a Wii Remote's IR pointer does not move when it is twisted.
inline Step Evaluate(const float gyro[3], float dt, int level, bool pointerVisible) {
    Step step;
    const float gain = Gain(level);
    if (gain <= 0.0f || !pointerVisible || !(dt > 0.0f)) return step;
    const float pitch = gyro[0];
    const float yaw = gyro[1];
    if (!std::isfinite(pitch) || !std::isfinite(yaw)) return step;
    const float speed = std::sqrt(pitch * pitch + yaw * yaw);
    if (speed < kNoiseRadPerSec) return step;
    step.dx = -yaw * gain * dt;
    step.dy = -pitch * gain * dt;
    step.keepAlive = speed >= kKeepAliveRadPerSec;
    return step;
}

}  // namespace SpmGyroAim
