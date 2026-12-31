#pragma once
// Analog movement (the "omni" switch, off by default): the pair the game moves on, at any angle.
//
// SPM was built for a sideways Wii Remote, so it never sees a stick. Every frame the game's input
// sampler (func_80150128) invents one: MarioWork's pseudoJoystickX/Y (offsets +790/+791, signed
// bytes) are set from the direction buttons to -127, 0 or +127 per axis, and everything downstream
// of the pair - the (direction, speed) getter func_801505B0 with its angleABf/distABf float math,
// the facing chase in marioMakeDispDir, the direction fields marioMain stores from the getter - is
// continuous. The pair is the only place 8-way is created, so a real stick only has to reach it.
//
// This header is the arithmetic of that reach, kept pure so tools/tests/run_host_tests.sh can check
// it with no game: a stick vector in the sampler's own screen frame (x right, y DOWN, -1..1)
// becomes the pair, under the port's own rules:
//
// - The dead zone belongs to whatever the stick is on: a source hands over (0, 0) wherever it
//   presses no direction either, and then the pair is not ours to write, so D-pad and keyboard
//   play stays bit-identical. Pads use 48 of 127; the touch stick's is a setting, and its small
//   one is less. A tilt below 48 keeps its angle and counts as 48: before that, the buttons'
//   full +-127 stood there, so a lighter push ran at full strength in eight ways only.
// - From there on the values are proportional (round(127 * axis)), clamped to +-127. Nothing rescales
//   them after the dead zone: the game's getter compares magnitudes against its own constants,
//   and a diagonal at full tilt comes out (90, 90), magnitude ~127 like a cardinal - where the
//   buttons' diagonal is (127, 127), magnitude ~180. Which of those the game prefers is its
//   business (its speed selection clamps); ours is only to hand it the true vector.
// - The flipped-controls status inverts both axes in the sampler's own synthesis; FlippedControls
//   reads the same two words the sampler branches on, and ForFrame applies the same inversion.
// - Decide carries the lock rule, and it is deliberately not a re-derivation: the sampler itself
//   is the oracle. By the time it returns, a locked frame (MarioWork flags & 0xA, marioChkKey
//   returning 0) or an axis-masked frame (trigFlags bit 27) has its pair at (0, 0) - the sampler
//   zeroes it after synthesizing - while any frame the game accepted input on holds the buttons'
//   pair, which is non-zero whenever a direction is held. So the hook overwrites only a non-zero
//   pair: resurrecting a zeroed one would undo locks and scripted axis masks, and writing over a
//   centred stick's (0, 0) would invent input nobody gave.
//
// - Allowed keeps two things the buttons had. An axis whose button is held and that the sampler
//   still left at 0 is masked by a script on that axis alone: it stays 0. And in 2D an axis with
//   no button held stays 0, because there up and down are doors and ducking, not steering: a
//   thumb running right a little low must not duck.
//
// The one sampler product the hook does not touch: the float at +808 it computes from its own
// synthesized pair before returning. Predicates that read it (func_801508B0, the walk-to-dash
// gate among them) keep judging the buttons' version in this prototype; the pair's consumers
// (the getter, the predicate family, marioMain's stored direction fields) all see the analog one.

#include <cmath>
#include <cstdint>

namespace OmniMove {

// The least a stick counts for, as a fraction of full tilt: virtual_remote.cpp's kStickThreshold
// (48) over aurora's +-127 stick range.
constexpr float kLeast = 48.0f / 127.0f;

// A pseudo-joystick pair to write, or nothing to write (active false).
struct Pair {
    bool active = false;
    int x = 0;  // -127..127, right positive
    int y = 0;  // -127..127, DOWN positive (the sampler's frame)
};

inline int Axis(float v) {
    const float scaled = std::round(v * 127.0f);
    if (scaled < -127.0f) return -127;
    if (scaled > 127.0f) return 127;
    return static_cast<int>(scaled);
}

// The pair for a stick at (sx, sy) in the sampler's screen frame, or inactive when the stick is
// centred (or inside its source's dead zone, which arrives as centred) or not finite.
inline Pair PseudoJoystick(float sx, float sy) {
    Pair pair;
    if (!std::isfinite(sx) || !std::isfinite(sy)) return pair;
    const float tilt = std::sqrt(sx * sx + sy * sy);
    if (tilt < 0.01f) return pair;
    if (tilt < kLeast) {
        sx *= kLeast / tilt;
        sy *= kLeast / tilt;
    }
    pair.active = true;
    pair.x = Axis(sx);
    pair.y = Axis(sy);
    return pair;
}

// The sampler's flipped-controls branch, taken when either word says so: the value at
// MarioWork+4 with its top bit set (read by the sampler's inlined leaf 0x8012AA7C), or the
// value at MarioWork+16 with bit 0x10 set (its statusFlags test).
inline bool FlippedControls(uint32_t wordAt4, uint32_t wordAt16) {
    return (wordAt4 & 0x80000000u) != 0 || (wordAt16 & 0x10u) != 0;
}

// The pair as the frame needs it: flipped controls invert both axes, as the sampler's own
// flipped synthesis does.
inline Pair ForFrame(Pair pair, bool flipped) {
    if (flipped) {
        pair.x = -pair.x;
        pair.y = -pair.y;
    }
    return pair;
}

// The pair with the axes left out that must stay as the sampler has them (see the header comment).
// `heldX`, `heldY`: a direction button of that axis is held; `currentX`, `currentY`: the sampler's.
inline Pair Allowed(Pair pair, int currentX, int currentY, bool heldX, bool heldY, bool in3d) {
    if (currentX == 0 && (heldX || !in3d)) pair.x = 0;
    if (currentY == 0 && (heldY || !in3d)) pair.y = 0;
    return pair;
}

// Whether the hook may write: the switch on, a live stick, and a pair the sampler left non-zero
// (see the header comment: a zero pair at sampler exit is the sampler's own lock/mask verdict).
inline bool Decide(bool on, int currentX, int currentY, const Pair& pair) {
    return on && pair.active && (currentX != 0 || currentY != 0);
}

} // namespace OmniMove
