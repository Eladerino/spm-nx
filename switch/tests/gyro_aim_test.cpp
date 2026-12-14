// Host test for gyro aiming (issue #13). No guest, no libnx: the header is pure.
//   c++ -std=c++17 -Wall -Wextra switch/tests/gyro_aim_test.cpp -o /tmp/gyro-aim-test
#include <cmath>
#include <cstdio>
#include <limits>

#include "../../wiicompiled/runtime/include/spm_gyro_aim.h"

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}
bool Near(float a, float b) { return std::fabs(a - b) < 1e-5f; }
constexpr float kDt = 1.0f / 30.0f;
}  // namespace

int main() {
    using SpmGyroAim::Evaluate;

    // Off moves nothing, however hard the turn.
    {
        const float g[3] = {2.0f, 2.0f, 0.0f};
        const auto s = Evaluate(g, kDt, 0, true);
        Check(s.dx == 0.0f && s.dy == 0.0f && !s.keepAlive, "off is inert");
    }
    // The gyro never brings the pointer up.
    {
        const float g[3] = {5.0f, 5.0f, 0.0f};
        const auto s = Evaluate(g, kDt, 3, false);
        Check(s.dx == 0.0f && s.dy == 0.0f && !s.keepAlive, "hidden pointer stays hidden");
    }
    // Noise holds still.
    {
        const float g[3] = {0.02f, -0.01f, 0.5f};
        const auto s = Evaluate(g, kDt, 2, true);
        Check(s.dx == 0.0f && s.dy == 0.0f && !s.keepAlive, "noise band (roll ignored)");
    }
    // Directions in SDL's frame: +y (turn left) moves the pointer left, +x
    // (far end up) moves it up, which is -y in KPAD's down-positive pos.
    {
        const float left[3] = {0.0f, 1.0f, 0.0f};
        const auto s = Evaluate(left, kDt, 2, true);
        Check(s.dx < 0.0f && s.dy == 0.0f && s.keepAlive, "turn left aims left");
        Check(Near(s.dx, -4.0f * kDt), "med gain");
        const float up[3] = {1.0f, 0.0f, 0.0f};
        const auto u = Evaluate(up, kDt, 2, true);
        Check(u.dy < 0.0f && u.dx == 0.0f, "tilt up aims up");
    }
    // Slow drift moves but does not keep the pointer alive.
    {
        const float g[3] = {0.0f, 0.1f, 0.0f};
        const auto s = Evaluate(g, kDt, 2, true);
        Check(s.dx != 0.0f && !s.keepAlive, "slow drift lets the pointer time out");
    }
    // Steps get stronger in order.
    Check(SpmGyroAim::Gain(1) < SpmGyroAim::Gain(2) && SpmGyroAim::Gain(2) < SpmGyroAim::Gain(3), "gain order");
    Check(SpmGyroAim::Gain(4) == 0.0f && SpmGyroAim::Gain(-1) == 0.0f, "out of range is off");
    // Med: about 15 degrees of turn crosses half the screen.
    {
        const float turn = 15.0f * 3.14159265f / 180.0f;
        Check(std::fabs(SpmGyroAim::Gain(2) * turn - 1.0f) < 0.1f, "med is ~15 degrees per half-screen");
    }
    // A bad sample or a zero frame time moves nothing.
    {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float g[3] = {nan, 1.0f, 0.0f};
        Check(Evaluate(g, kDt, 2, true).dx == 0.0f, "NaN sample ignored");
        const float h[3] = {1.0f, 1.0f, 0.0f};
        Check(Evaluate(h, 0.0f, 2, true).dx == 0.0f, "zero dt ignored");
    }

    if (failures == 0) std::printf("gyro aim test: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
