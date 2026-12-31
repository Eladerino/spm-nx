// Analog movement: the pair the game moves on, from a real stick (runtime/include/omni_move.h).
#include "omni_move.h"

#include <cmath>
#include <cstdio>
#include <limits>

using namespace OmniMove;

static int g_checks = 0, g_failed = 0;
static void expect(bool ok, const char* what) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    std::printf("FAILED %s\n", what);
}

static void pairIs(float sx, float sy, bool active, int x, int y, const char* what) {
    const Pair p = PseudoJoystick(sx, sy);
    expect(p.active == active && p.x == x && p.y == y, what);
}

int main() {
    // The dead zone is the source's business: it hands over (0, 0). Whatever it does hand over steers,
    // and counts for at least 48 of 127 at its own angle.
    pairIs(0.f, 0.f, false, 0, 0, "centred: inactive");
    pairIs(0.2f, 0.f, true, 48, 0, "the touch stick's small dead zone: 48, not the buttons' 127");
    pairIs(-0.2f, 0.2f, true, -34, 34, "a small diagonal keeps its angle");
    pairIs(kLeast, 0.f, true, 48, 0, "at the least");
    pairIs(0.4f, 0.f, true, 51, 0, "past the least: proportional");

    // Cardinals at full tilt are the buttons' own values.
    pairIs(1.f, 0.f, true, 127, 0, "full right");
    pairIs(-1.f, 0.f, true, -127, 0, "full left");
    pairIs(0.f, 1.f, true, 0, 127, "full down (the sampler's frame)");
    pairIs(0.f, -1.f, true, 0, -127, "full up (the sampler's frame)");

    // Proportional in between, symmetric in every direction.
    pairIs(0.5f, 0.f, true, 64, 0, "half right rounds to 64");
    pairIs(-0.5f, 0.f, true, -64, 0, "half left rounds to -64");
    pairIs(0.f, -0.5f, true, 0, -64, "half up");
    pairIs(0.25f, -0.75f, true, 32, -95, "a mixed tilt keeps both axes proportional");

    // A full diagonal is (90, 90): magnitude ~127 like a cardinal, not the buttons' (127, 127).
    const float diag = std::sqrt(0.5f);
    pairIs(diag, diag, true, 90, 90, "full diagonal down-right");
    pairIs(-diag, -diag, true, -90, -90, "full diagonal up-left");

    // Past the rim (a square gate's corners) clamps per axis.
    pairIs(1.5f, 0.f, true, 127, 0, "past full right clamps");
    pairIs(2.f, -2.f, true, 127, -127, "a square corner clamps both axes");

    // Not finite is not input.
    pairIs(std::numeric_limits<float>::quiet_NaN(), 0.f, false, 0, 0, "NaN x: inactive");
    pairIs(0.f, std::numeric_limits<float>::infinity(), false, 0, 0, "infinite y: inactive");

    // Flipped controls: the sampler's own two tests, on the words it reads.
    expect(!FlippedControls(0, 0), "no flip: neither word set");
    expect(FlippedControls(0x80000000u, 0), "flip: top bit of the +4 word");
    expect(FlippedControls(0, 0x10u), "flip: 0x10 in the +16 word");
    expect(FlippedControls(0x80000000u, 0x10u), "flip: both words set");
    expect(!FlippedControls(0x7FFFFFFFu, 0xEFu), "no flip: neighbouring bits are not the tests");

    // ...and the inversion itself, both axes at once, as the sampler's flipped synthesis does.
    const Pair flipped = ForFrame(PseudoJoystick(0.5f, -1.f), true);
    expect(flipped.active && flipped.x == -64 && flipped.y == 127, "flipped: both axes invert");
    const Pair plain = ForFrame(PseudoJoystick(0.5f, -1.f), false);
    expect(plain.active && plain.x == 64 && plain.y == -127, "unflipped: the pair passes through");

    // A scripted mask on one axis: its button is held and the sampler still says 0.
    const Pair both = PseudoJoystick(0.7f, 0.7f);
    Pair kept = Allowed(both, 127, 0, true, true, true);
    expect(kept.x == 89 && kept.y == 0, "masked down: stays 0 while right steers");
    kept = Allowed(both, 0, 127, true, true, true);
    expect(kept.x == 0 && kept.y == 89, "masked across: stays 0 while down steers");
    // Right and a little down, only right held: steering in 3D, no ducking in 2D.
    const Pair low = PseudoJoystick(0.95f, 0.3f);
    kept = Allowed(low, 127, 0, true, false, true);
    expect(kept.x == 121 && kept.y == 38, "3D: the small part steers too");
    kept = Allowed(low, 127, 0, true, false, false);
    expect(kept.x == 121 && kept.y == 0, "2D: a thumb running right a little low doesn't duck");
    kept = Allowed(both, 127, 127, true, true, false);
    expect(kept.x == 89 && kept.y == 89, "2D: a clear push down still counts");

    // The lock rule: only a pair the sampler left non-zero may be overwritten.
    const Pair live = PseudoJoystick(1.f, 0.f);
    expect(Decide(true, -127, 0, live), "on, stick live, buttons' pair present: write");
    expect(Decide(true, 0, 127, live), "on, stick live, pair on the other axis: write");
    expect(!Decide(true, 0, 0, live), "on, stick live, pair zeroed by the sampler: locked, no write");
    expect(!Decide(false, -127, 0, live), "off: never write");
    expect(!Decide(true, -127, 0, PseudoJoystick(0.f, 0.f)), "on, stick centred: no write");

    std::printf("omni_move: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
