#pragma once

// A phone's on-screen controls and motion: what the Options menu's Controls page sets and the
// app's own code (android/.../TouchSettings.java) reads. Kept in Config.toml under [touch] as
// small whole numbers, one per row, so the launcher and the running game share one store.
// The order here is the order the app gets them in; TouchSettings.java lists the same keys and
// tools/android/tests/check_touch_settings.py keeps the two from drifting apart.

#include <array>
#include <cstddef>

namespace TouchSettings {

enum Id : int {
    kControls,    // 0 Auto (away while a controller is in use), 1 Always, 2 Off
    kMoveWith,    // 0 floating stick, 1 fixed stick, 2 D-pad
    kOpacity,     // 85, 60, 40, 25 percent
    kSize,        // Small, Normal, Large, Largest
    kSwap,        // the stick and the buttons change sides
    kVibrate,
    kStickSize,   // Small, Normal, Large, Largest
    kStickPush,   // how far to a full push: Short, Normal, Long
    kStickDead,   // how far before Mario moves: Small, Normal, Large
    kStickFollow, // a floating stick trails the thumb
    kStickHide,   // a floating stick shows only while held
    kShake,       // shaking the phone: 0 Off, 1 Light, 2 Normal, 3 Firm
    kTilt,        // tilting the phone steers the arcade games
    kLook,        // the buttons' look: 0 Plain, 1 Paper
    kMenuFull,    // the Options menu: 0 beside the game, 1 full screen
    kSwapLook,    // the two swap buttons: 0 Icons, 1 Cards
    kCount
};

struct Def {
    const char* key;
    int value;  // the default
    int steps;  // values run 0 .. steps-1
};

inline constexpr std::array<Def, kCount> kDefs{{
    {"controls", 0, 3},
    {"move_with", 0, 3},
    {"opacity", 1, 4},
    {"size", 1, 4},
    {"swap_sides", 0, 2},
    {"vibrate", 1, 2},
    {"stick_size", 1, 4},
    {"stick_push", 1, 3},
    {"stick_dead", 1, 3},
    {"stick_follow", 1, 2},
    {"stick_hide", 0, 2},
    {"shake", 2, 4},
    {"tilt", 1, 2},
    {"look", 0, 2},
    {"menu_full", 0, 2},
    {"swap_look", 0, 2},
}};

// Any thread; read from Config.toml on the first call.
int Get(Id id) noexcept;
// Game thread: applies at once and saves.
void Set(Id id, int value);
void ResetDefaults();
// Goes up with every Set, so the app only re-reads when something changed.
unsigned Revision() noexcept;

// Things only the app can do, asked for by a menu row and picked up by its poll. One at a time.
enum class Request : int { None, EditLayout, StickArea, QuitToLauncher, RestartGame, ShareLogs, AddMod, AddCheats };
void Ask(Request request) noexcept;
Request TakeRequest() noexcept;

} // namespace TouchSettings
