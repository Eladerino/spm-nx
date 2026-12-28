// Host test for the quick character / Pixl choice logic and the SDL shim's
// button edge detection. No guest, no libnx: both headers are pure.
//   c++ -std=c++17 -Wall -Wextra switch/tests/quick_cycle_test.cpp -o /tmp/quick-cycle-test
#include <cmath>
#include <cstdio>
#include <initializer_list>

#include "../../wiicompiled/runtime/include/spm_quick_cycle.h"
#include "../../wiicompiled/runtime/include/spm_radial.h"
#include "../sdl3_shim/sdl3_shim_button_edges.h"

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}
using SpmQuickCycle::PouchSlot;
}  // namespace

int main() {
    // Pixls: slot order after the current one, wrapping, skipping the
    // empty, the not-selectable and Tippi.
    const PouchSlot pixls[16] = {
        {true, 221}, {true, 222}, {false, 223}, {true, 220},
        {true, 224}, {},          {true, 225},
    };
    Check(SpmQuickCycle::NextPixlId(pixls, 16, 221) == 222, "pixl next");
    Check(SpmQuickCycle::NextPixlId(pixls, 16, 222) == 224, "pixl skips not-selectable and Tippi");
    Check(SpmQuickCycle::NextPixlId(pixls, 16, 225) == 221, "pixl wraps");
    Check(SpmQuickCycle::NextPixlId(pixls, 16, 0) == 221, "pixl none in use starts at first");
    Check(SpmQuickCycle::NextPixlId(pixls, 16, 999) == 221, "pixl current in no slot starts at first");
    Check(SpmQuickCycle::NextPixlId(pixls, 16, 223) == 224, "pixl current not selectable moves on");

    const PouchSlot one[16] = {{true, 221}};
    Check(SpmQuickCycle::NextPixlId(one, 16, 221) == 0, "pixl only one is a no-op");
    Check(SpmQuickCycle::NextPixlId(one, 16, 0) == 0, "pixl fewer than two is a no-op");
    const PouchSlot none[16] = {};
    Check(SpmQuickCycle::NextPixlId(none, 16, 0) == 0, "pixl empty pouch");
    const PouchSlot dup[16] = {{true, 221}, {true, 221}, {true, 220}};
    Check(SpmQuickCycle::NextPixlId(dup, 16, 221) == 0, "pixl duplicates count once");
    const PouchSlot dup2[16] = {{true, 221}, {true, 221}, {true, 222}};
    Check(SpmQuickCycle::NextPixlId(dup2, 16, 221) == 222, "pixl duplicate is not cycled to");
    Check(SpmQuickCycle::NextPixlId(nullptr, 16, 221) == 0, "pixl null");

    // Characters: the slot must hold its own character and be selectable.
    const PouchSlot chars[4] = {{true, 216}, {true, 217}, {false, 218}, {true, 219}};
    Check(SpmQuickCycle::NextCharacterIndex(chars, 4, 0) == 1, "hero next");
    Check(SpmQuickCycle::NextCharacterIndex(chars, 4, 1) == 3, "hero skips not-selectable");
    Check(SpmQuickCycle::NextCharacterIndex(chars, 4, 3) == 0, "hero wraps");
    const PouchSlot mario[4] = {{true, 216}};
    Check(SpmQuickCycle::NextCharacterIndex(mario, 4, 0) == -1, "hero only Mario is a no-op");
    const PouchSlot wrong[4] = {{true, 216}, {true, 219}};
    Check(SpmQuickCycle::NextCharacterIndex(wrong, 4, 0) == -1, "hero slot must hold its character");
    Check(SpmQuickCycle::NextCharacterIndex(chars, 4, -1) == -1, "hero bad current");
    Check(SpmQuickCycle::NextCharacterIndex(chars, 4, 4) == -1, "hero current out of range");

    // Button edges: prime without events, then one change per transition.
    Sdl3ShimButtonEdges edges = {};
    uint64_t effective = 0;
    Check(sdl3_shim_button_edges_update(&edges, 0x5, true, &effective) == 0 && effective == 0x5,
          "edges first sample primes, no spurious downs");
    Check(sdl3_shim_button_edges_update(&edges, 0x5, true, &effective) == 0, "edges stable");
    Check(sdl3_shim_button_edges_update(&edges, 0x7, true, &effective) == 0x2 && effective == 0x7,
          "edges one down");
    Check(sdl3_shim_button_edges_update(&edges, 0x2, true, &effective) == 0x5 && effective == 0x2,
          "edges two ups");
    Check(sdl3_shim_button_edges_update(&edges, 0x2, false, &effective) == 0x2 && effective == 0,
          "edges disconnect releases held buttons");
    Check(sdl3_shim_button_edges_update(&edges, 0, false, &effective) == 0, "edges still disconnected");
    Check(sdl3_shim_button_edges_update(&edges, 0x8, true, &effective) == 0 && effective == 0x8,
          "edges reconnect primes again");
    Check(sdl3_shim_button_edges_update(&edges, 0, true, &effective) == 0x8 && effective == 0,
          "edges release after reconnect");

    // Radial revalidation helpers.
    Check(SpmQuickCycle::PixlSelectable(pixls, 16, 224), "radial pixl selectable");
    Check(!SpmQuickCycle::PixlSelectable(pixls, 16, 223), "radial pixl not selectable");
    Check(!SpmQuickCycle::PixlSelectable(pixls, 16, 220), "radial Tippi never");
    Check(!SpmQuickCycle::PixlSelectable(pixls, 16, 0), "radial pixl none");
    Check(SpmQuickCycle::CharacterSelectable(chars, 4, 3), "radial hero selectable");
    Check(!SpmQuickCycle::CharacterSelectable(chars, 4, 2), "radial hero not selectable");
    Check(!SpmQuickCycle::CharacterSelectable(wrong, 4, 1), "radial hero wrong slot");

    // Radial geometry: entry 0 at the top, clockwise, deadzone inside.
    Check(SpmRadial::IndexForStick(4, 0.0f, -1.0f) == 0, "radial top");
    Check(SpmRadial::IndexForStick(4, 1.0f, 0.0f) == 1, "radial right");
    Check(SpmRadial::IndexForStick(4, 0.0f, 1.0f) == 2, "radial bottom");
    Check(SpmRadial::IndexForStick(4, -1.0f, 0.0f) == 3, "radial left");
    Check(SpmRadial::IndexForStick(4, 0.2f, -0.2f) == -1, "radial deadzone");
    Check(SpmRadial::IndexForStick(0, 1.0f, 0.0f) == -1, "radial no entries");
    Check(SpmRadial::EaseOutBack(0.0f) == 0.0f && SpmRadial::EaseOutBack(-1.0f) == 0.0f, "radial pop starts shut");
    Check(SpmRadial::EaseOutBack(1.0f) == 1.0f && SpmRadial::EaseOutBack(2.0f) == 1.0f, "radial pop lands exact");
    Check(SpmRadial::EaseOutBack(0.8f) > 1.0f, "radial pop overshoots like paper");
    for (int count = 1; count <= 16; ++count) {
        for (int i = 0; i < count; ++i) {
            const float a = 6.283185307f * float(i) / float(count);
            Check(SpmRadial::IndexForStick(count, std::sin(a), -std::cos(a)) == i,
                  "radial every disc centre aims at itself");
        }
    }
    // Just either side of the boundary between plate 0 and plate 1 of 13.
    // The plates sit on an ellipse, so the boundary direction is stretched
    // by the same radii the plates are.
    {
        const float half = 3.141592654f / 13.0f;
        const SpmRadial::Layout layout = SpmRadial::LayoutFor(13);
        const auto toward = [&](float a) {
            return SpmRadial::IndexForStick(13, std::sin(a) * layout.ringX / 200.0f,
                                            -std::cos(a) * layout.ringY / 200.0f);
        };
        Check(toward(half - 0.01f) == 0, "radial boundary low side");
        Check(toward(half + 0.01f) == 1, "radial boundary high side");
    }

    // One hero or one Pixl (the touch buttons open that ring too): every aim and step stays on it.
    {
        SpmRadial::Selector one;
        one.Open(1, 0, 0);
        one.Aim(0.0f, 0.0f, 10);
        one.Aim(-1.0f, 0.4f, 20);
        one.Step(1, 30);
        one.Step(-1, 40);
        Check(one.open && one.highlighted == 0 && one.Confirm() == 0, "radial with a single entry");
    }

    // Recentring: a click while moving preselects nothing.
    SpmRadial::Selector sel;
    sel.Open(4, 2, 1000);
    Check(sel.open && sel.highlighted == 2, "radial opens on current");
    Check(!sel.Aim(1.0f, 0.0f, 1100) && sel.highlighted == 2, "radial held stick ignored");
    Check(!sel.Aim(0.3f, 0.0f, 1200) && !sel.stickArmed, "radial near centre is not centred");
    Check(!sel.Aim(0.0f, 0.0f, 1300) && sel.stickArmed, "radial recentre arms");
    Check(sel.Aim(1.0f, 0.0f, 1400) && sel.highlighted == 1, "radial aim after recentre");
    Check(!sel.Aim(0.0f, 0.0f, 1500) && sel.highlighted == 1, "radial centred stick keeps highlight");

    // D-pad steps wrap both ways; timeout is inactivity, not age.
    sel.Step(-1, 2000);
    Check(sel.highlighted == 0, "radial step back");
    sel.Step(-1, 2100);
    Check(sel.highlighted == 3, "radial step wraps back");
    sel.Step(1, 2200);
    Check(sel.highlighted == 0, "radial step wraps forward");
    Check(!sel.TimedOut(2200 + SpmRadial::kTimeoutMs - 1), "radial not timed out yet");
    Check(sel.TimedOut(2200 + SpmRadial::kTimeoutMs), "radial timed out");
    sel.Aim(1.0f, 0.0f, 5000);
    Check(!sel.TimedOut(5000 + SpmRadial::kTimeoutMs - 1), "radial aim resets timeout");

    // Cancel and confirm close exactly once.
    sel.Cancel();
    Check(!sel.open && sel.Confirm() == -1 && !sel.TimedOut(999999), "radial cancel");
    sel.Open(13, 12, 0);
    sel.Step(1, 10);
    Check(sel.Confirm() == 0 && !sel.open && sel.Confirm() == -1, "radial confirm once");
    sel.Open(4, 99, 0);
    Check(sel.highlighted == 0, "radial bad current falls to first");

    // The closing press must not leak, on any close path. The race that
    // leaked on hardware: the SDL press closes the menu before the game
    // thread samples the button held, so the open samples never see it.
    {
        constexpr uint32_t kA = 0x0800, kB = 0x0400, kOther = 0x0100;
        SpmRadial::InputGuard guard;
        uint32_t hold = 0, classic = 0;
        bool pointer = true;
        guard.Apply(true, hold, classic, pointer);
        Check(hold == 0 && !pointer, "radial pointer blanked while open");
        guard.MenuClosed();  // A confirm, never sampled while open
        hold = kA; pointer = true;
        guard.Apply(false, hold, classic, pointer);
        Check(hold == 0, "radial A confirm captured after close");
        hold = kA;
        guard.Apply(false, hold, classic, pointer);
        Check(hold == 0, "radial A held stays suppressed across the unfreeze");
        hold = kA | kOther;
        guard.Apply(false, hold, classic, pointer);
        Check(hold == kOther, "radial a fresh button beside the held A still works");
        hold = 0;
        guard.Apply(false, hold, classic, pointer);
        hold = kA;
        guard.Apply(false, hold, classic, pointer);
        Check(hold == kA, "radial A works again after release");
        // B cancel on either radial is the same capture, Classic bits too.
        guard.MenuClosed();
        hold = kB; classic = 0x20;
        guard.Apply(false, hold, classic, pointer);
        Check(hold == 0 && classic == 0, "radial B cancel captured after close");
        hold = kB; classic = 0x20;
        guard.Apply(false, hold, classic, pointer);
        Check(hold == 0 && classic == 0, "radial B held stays suppressed");
        hold = 0; classic = 0;
        guard.Apply(false, hold, classic, pointer);
        hold = kB;
        guard.Apply(false, hold, classic, pointer);
        Check(hold == kB, "radial B works again after release");
        // Timeout or same-click with a button held, then a disconnect.
        guard.MenuClosed();
        hold = kOther;
        guard.Apply(false, hold, classic, pointer);
        Check(hold == 0, "radial timeout captures what is held");
        hold = 0; classic = 0;  // the pad vanished: nothing held
        guard.Apply(false, hold, classic, pointer);
        hold = kOther;
        guard.Apply(false, hold, classic, pointer);
        Check(hold == kOther, "radial disconnect sticks nothing");
        // A sample racing the close, still seeing the menu open, must not
        // spend the capture before the closing press is sampled.
        guard.MenuClosed();
        hold = 0;
        guard.Apply(true, hold, classic, pointer);
        hold = kA;
        guard.Apply(false, hold, classic, pointer);
        Check(hold == 0, "radial capture survives a sample racing the close");
        // No radial, nothing suppressed: the sample is untouched, which is
        // what leaves Options on its own path.
        SpmRadial::InputGuard idle;
        hold = kA | kB; classic = 0x20; pointer = true;
        idle.Apply(false, hold, classic, pointer);
        Check(hold == (kA | kB) && classic == 0x20 && pointer, "radial guard idle changes nothing");
    }
    {
        SpmRadial::PointerGuard pointer;
        Check(pointer.StickMayAim(false, true), "pointer stick aims normally");
        Check(!pointer.StickMayAim(true, true), "pointer stick is the ring's while open");
        Check(!pointer.StickMayAim(false, true), "pointer held stick summons nothing at the close");
        Check(pointer.StickMayAim(false, false), "pointer recentre hands the stick back");
        Check(pointer.StickMayAim(false, true), "pointer aims again after recentring");
    }

    // Name plates: no two touch, the ring fits the narrowest picture the
    // port presents (4:3 is 304 units to a side, 228 to the top; 16:9 is
    // wider still), the centre card clears every plate, pointing straight
    // at a plate selects it, and measured text always fits its plate.
    for (int count : {1, 2, 3, 4, 11, 13, 16}) {
        const SpmRadial::Layout layout = SpmRadial::LayoutFor(count);
        for (int i = 0; i < count; ++i) {
            const SpmRadial::Point p = SpmRadial::EntryPoint(count, i);
            Check(std::fabs(p.x) + layout.plateW * 0.5f + 4.0f <= 304.0f, "radial plate fits a 4:3 picture");
            Check(std::fabs(p.x) + layout.plateW * 0.5f + 4.0f <= 405.0f, "radial plate fits a 16:9 picture");
            Check(std::fabs(p.y) + layout.plateH * 0.5f + 4.0f <= 228.0f, "radial plate fits the height");
            Check(std::fabs(p.x) >= SpmRadial::kCentreW * 0.5f + layout.plateW * 0.5f ||
                      std::fabs(p.y) >= SpmRadial::kCentreH * 0.5f + layout.plateH * 0.5f,
                  "radial plate clears the centre card");
            const float len = std::sqrt(p.x * p.x + p.y * p.y);
            Check(SpmRadial::IndexForStick(count, p.x / len, -p.y / len) == i,
                  "radial pointing at a plate selects it");
            for (int j = i + 1; j < count; ++j) {
                const SpmRadial::Point q = SpmRadial::EntryPoint(count, j);
                Check(std::fabs(p.x - q.x) >= layout.plateW || std::fabs(p.y - q.y) >= layout.plateH,
                      "radial plates never overlap");
            }
        }
        // A long localized name, measured far wider than its plate, and a
        // short one: the fitted size fits the long one and never grows.
        const float inner = layout.plateW - 18.0f;
        const float fitted = SpmRadial::FitTextSize(layout.textSize, inner * 2.5f, inner);
        Check(fitted < layout.textSize && std::fabs(inner * 2.5f * fitted / layout.textSize - inner) < 0.01f,
              "radial long name fits its plate exactly");
        Check(SpmRadial::FitTextSize(layout.textSize, inner * 0.5f, inner) == layout.textSize,
              "radial short name keeps the base size");
        Check(SpmRadial::FitTextSize(layout.textSize, 0.0f, inner) == layout.textSize,
              "radial unmeasured name keeps the base size");
        Check(layout.iconSize + layout.textSize <= layout.plateH, "radial icon and name fit the card");
        Check(layout.iconSize <= layout.plateW - 12.0f, "radial icon fits the card width");
    }

    if (failures != 0) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("quick cycle test: all checks passed\n");
    return 0;
}
