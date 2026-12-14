#pragma once

#include <cmath>
#include <cstdint>

// The choice half of the L3/R3 radial (settings_overlay.cpp), kept free of
// SDL, ImGui and guest memory so a host test can cover it
// (switch/tests/quick_cycle_test.cpp). Entry 0 sits at the top and the rest
// run clockwise, the same order the plates are drawn in. Stick coordinates
// are SDL's: +x right, +y down, about -1..1.
namespace SpmRadial {

inline constexpr float kRecentreRadius = 0.25f;
inline constexpr float kAimRadius = 0.45f;
inline constexpr int64_t kTimeoutMs = 8000;

// Where the name plates sit, in the overlay's layout units (456 across the
// picture's height, so 228 to the top or bottom edge; a 4:3 picture is 304
// to either side, 16:9 about 405). The ring is an ellipse, wider than it is
// tall because every picture the port presents is, and the entries are
// paper cards carrying the game's own icon for the item over its name,
// rather than discs: a name is a wide, short thing, and the first hardware
// run showed plain circles either clipping it or shrinking it past reading.
// Every tier is sized so no two cards touch
// and the whole ring fits the narrowest picture (4:3), which the host test
// checks for every count it covers; the selected card is drawn last,
// lifted a touch over its neighbours, but its resting geometry is the
// tier's, so the fit the test checks is the fit on screen. Text is measured at run time in whatever
// font and language the player has and one uniform size is fitted to the
// longest name (FitTextSize below), so no name is hard-coded here and a
// long localized name shrinks the ring's text together instead of
// overflowing its plate. The centre card always carries the highlighted
// name at reading size.
struct Layout {
    float ringX, ringY;    // the ellipse the card centres sit on
    float plateW, plateH;  // one card: the game's icon over the name
    float textSize;        // before fitting to the longest measured name
    float iconSize;        // the icon's square, inside the card with the name under it
};
inline Layout LayoutFor(int count) {
    if (count <= 4) return {190.0f, 150.0f, 156.0f, 116.0f, 20.0f, 74.0f};
    if (count <= 8) return {220.0f, 172.0f, 112.0f, 80.0f, 17.0f, 50.0f};
    if (count <= 11) return {228.0f, 176.0f, 100.0f, 70.0f, 16.0f, 42.0f};
    if (count <= 13) return {238.0f, 186.0f, 94.0f, 56.0f, 15.0f, 32.0f};
    return {242.0f, 190.0f, 76.0f, 50.0f, 14.0f, 28.0f};
}
// The centre card, one size for every ring: title tab, the highlighted
// icon large, its name at reading size, and the buttons. Sized to clear
// every tier's cards, which the host test checks count by count.
inline constexpr float kCentreW = 168.0f, kCentreH = 128.0f;
// Opening pop: 0 at the click, a paper overshoot, then exactly 1. Pure so
// the host test can pin the ends; the draw staggers it a little per card.
inline float EaseOutBack(float t) {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    const float u = t - 1.0f;
    return 1.0f + 2.70158f * u * u * u + 1.70158f * u * u;
}
struct Point {
    float x, y;  // layout units, +y up, entry 0 at the top, clockwise
};
inline Point EntryPoint(int count, int index) {
    const Layout layout = LayoutFor(count);
    constexpr float kPi = 3.14159265358979323846f;
    const float a = 2.0f * kPi * float(index) / float(count > 0 ? count : 1);
    return {std::sin(a) * layout.ringX, std::cos(a) * layout.ringY};
}
// The size at which text measured `measuredAtBase` wide at `base` fits
// `maxWidth`, never larger than the base. No floor: a floor would be a
// promise to overflow, and the centre card carries the name large anyway.
inline float FitTextSize(float base, float measuredAtBase, float maxWidth) {
    return measuredAtBase > maxWidth && measuredAtBase > 0.0f ? base * maxWidth / measuredAtBase : base;
}

// The buttons a radial menu owns, across its close. The first hardware run
// leaked the confirming A and the cancelling B into the game: the press is
// handled as an SDL event, which closes the menu before the game thread's
// next KPAD sample ever sees the button held, so suppression that only
// records buttons sampled while the menu is open records nothing. Closing
// therefore arms a capture: the first sample after the close, whatever it
// holds, is suppressed until each button is let go. That one rule covers
// A confirm, B cancel, the same click, the timeout, leaving the map and a
// disconnect (a vanished pad samples as nothing held, which clears the
// suppression instead of sticking it), and it is radial-only state, so
// Options keeps its own working path untouched. The pointer is blanked
// while the menu is open: the guest input block zeroes buttons and sticks
// but never the emulated IR pointer, so Tippi's pointer walked in over a
// frozen world when the Pixl stick moved.
struct InputGuard {
    uint32_t suppressed = 0, suppressedClassic = 0;
    bool captureNext = false;

    void MenuClosed() { captureNext = true; }

    void Apply(bool menuOpen, uint32_t& hold, uint32_t& classic, bool& pointerValid) {
        suppressed &= hold;  // let go is let go: nothing stays suppressed past its release
        suppressedClassic &= classic;
        if (menuOpen || captureNext) {
            suppressed |= hold;
            suppressedClassic |= classic;
            // The capture is spent only by a sample taken after the close:
            // one that races the close and still sees the menu open must
            // not spend it before the closing press can be sampled.
            if (!menuOpen) captureNext = false;
        }
        if (menuOpen) pointerValid = false;
        hold &= ~suppressed;
        classic &= ~suppressedClassic;
    }
};

// The right stick as the IR pointer's source, across a radial menu. While
// the menu is up the stick aims the ring, not Tippi, and a stick still held
// over at the close must not summon her the moment the world resumes: it
// aims the pointer again only after it has been seen centred once, the
// same recentring rule the ring itself uses.
struct PointerGuard {
    bool needsCentre = false;

    bool StickMayAim(bool menuOpen, bool stickDeflected) {
        if (menuOpen) {
            needsCentre = true;
            return false;
        }
        if (needsCentre) {
            if (stickDeflected) return false;
            needsCentre = false;
        }
        return true;
    }
};

// The entry a stick direction points at, or -1 inside the aim deadzone.
// Boundaries sit halfway between neighbouring discs.
inline int IndexForStick(int count, float x, float y) {
    if (count <= 0 || x * x + y * y < kAimRadius * kAimRadius) return -1;
    constexpr float kPi = 3.14159265358979323846f;
    // The plates sit on an ellipse, so the stick is un-stretched by the same
    // radii before its angle is taken: pointing straight at a plate selects
    // that plate, and the boundaries stay halfway between neighbours.
    const Layout layout = LayoutFor(count);
    float angle = std::atan2(x / layout.ringX, -y / layout.ringY);  // 0 at the top, clockwise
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
