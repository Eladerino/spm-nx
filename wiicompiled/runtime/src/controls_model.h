#pragma once

// The resolved controls model shared by the Options binding table, the
// in-game Controls panel (both looks) and the menu footer. No game or
// runtime headers, so host tests can exercise it directly
// (tests/controls_model_tests.cpp).
//
// Bindings are config grammar names per action, in Keybinds order:
// 0-3 movement, 4 Jump/Confirm, 5 Use a Pixl/Cancel, 6 Flip/Use Tippi,
// 7 Shake, 8-9 tilt, 10 Pause, 11 Controls screen.
//
// Menu truth, once: Confirm answers to Jump plus Flip, Back to Use a Pixl.
// When one physical input carries both, FilterMenuInput lets Back win the
// shared press, so a shared input can never confirm. A config is therefore
// a lockout only when no confirm input is distinct from Back, Back itself
// is empty, or Pause is empty. An empty Jump with a bound Flip is NOT a
// lockout, and a partial Confirm/Back overlap with a distinct confirm
// input is usable as bound.

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace controls_model {

using Bindings = std::array<std::vector<std::string>, 12>;

constexpr int kJump = 4, kPixl = 5, kFlip = 6, kShake = 7, kPause = 10, kControls = 11;

// The input names the pad parser accepts (SDL gamepad grammar, stick axes
// carrying a direction). Unknown hand-edited names are dropped by the
// parser, so no surface may draw them as live inputs.
inline bool ValidInput(const std::string& name) {
    static const char* const kButtons[] = {
        "a", "b", "x", "y", "back", "guide", "start", "leftstick", "rightstick",
        "leftshoulder", "rightshoulder", "dpup", "dpdown", "dpleft", "dpright",
        "misc1", "rightpaddle1", "leftpaddle1", "rightpaddle2", "leftpaddle2", "touchpad",
        "lefttrigger", "righttrigger",
    };
    for (const char* b : kButtons)
        if (name == b) return true;
    static const char* const kAxes[] = {"leftx", "lefty", "rightx", "righty"};
    for (const char* a : kAxes)
        if (name == std::string(a) + "+" || name == std::string(a) + "-" || name == a) return true;
    return false;
}

inline std::vector<std::string> ValidOnly(const std::vector<std::string>& names) {
    std::vector<std::string> out;
    for (const std::string& n : names)
        if (ValidInput(n) && std::find(out.begin(), out.end(), n) == out.end()) out.push_back(n);
    return out;
}

inline bool Has(const std::vector<std::string>& v, const std::string& n) {
    return std::find(v.begin(), v.end(), n) != v.end();
}

// Confirm inputs that can actually confirm: Jump plus Flip, minus anything
// Back also carries (Back wins a shared press).
inline std::vector<std::string> DistinctConfirm(const Bindings& b) {
    std::vector<std::string> out;
    for (int action : {kJump, kFlip})
        for (const std::string& n : b[size_t(action)])
            if (!Has(b[kPixl], n) && !Has(out, n)) out.push_back(n);
    return out;
}

// Empty when usable; otherwise a player-readable reason. This is the one
// guard the binding table, the load-time repair and the tests all read.
inline std::string LockoutReason(const Bindings& b) {
    if (b[kPixl].empty()) return "Use a Pixl / Cancel needs at least one button, or menus cannot be left.";
    if (DistinctConfirm(b).empty())
        return "Jump / Confirm and Flip together need a button Cancel does not also use, or menus cannot be confirmed.";
    if (b[kPause].empty()) return "Pause menu needs at least one button.";
    return "";
}

// Minimal load-time repair of a hand-edited lockout, from the style's own
// defaults. Deliberate unbinds that are not lockouts (empty Jump with a
// bound Flip, empty Shake, empty Controls) are left exactly as saved.
// Returns a note naming what was restored, or empty when nothing changed.
inline std::string Repair(Bindings& b, const Bindings& defaults) {
    std::string note;
    const auto say = [&note](const char* what) {
        if (!note.empty()) note += " ";
        note += what;
    };
    if (b[kPixl].empty() && !defaults[kPixl].empty()) {
        b[kPixl].push_back(defaults[kPixl].front());
        say("Cancel had no button, so its default is back.");
    }
    if (DistinctConfirm(b).empty()) {
        bool fixed = false;
        for (int action : {kJump, kFlip}) {
            for (const std::string& n : defaults[size_t(action)]) {
                if (!Has(b[kPixl], n)) {
                    if (!Has(b[size_t(action)], n)) b[size_t(action)].push_back(n);
                    fixed = true;
                    break;
                }
            }
            if (fixed) break;
        }
        if (!fixed && b[kPixl].size() > 1) {
            // Every confirm default sits on Cancel too: hand one back to
            // Jump, keeping Cancel's remaining inputs.
            for (const std::string& n : defaults[kJump]) {
                if (Has(b[kPixl], n)) {
                    b[kPixl].erase(std::remove(b[kPixl].begin(), b[kPixl].end(), n), b[kPixl].end());
                    if (!Has(b[kJump], n)) b[kJump].push_back(n);
                    fixed = true;
                    break;
                }
            }
        }
        if (fixed) say("Menus had no confirm button of their own, so a default is back.");
    }
    if (b[kPause].empty() && !defaults[kPause].empty()) {
        b[kPause].push_back(defaults[kPause].front());
        say("Pause had no button, so its default is back.");
    }
    return note;
}

// The Kenney icon file (ui/buttons/<file>.png, tools/make-button-icons.py)
// for one input token, or empty when the vendored Nintendo set has no
// truthful art for it. This is the one token-to-file map: the panel, both
// Options looks and the tests all read it, so a surface can never show a
// different button from another. Only the Nintendo set ships per-button
// art; the caller keeps text for other styles and for a missing file.
//
// Stick clicks are the binding tokens leftstick/rightstick (capture refuses
// them, so they arrive hand-edited, plus the panel's fixed L3/R3 callouts),
// and they get the press art. The plain sticks the panel's seats and Move
// callout need are the synthetic tokens leftstick_plain/rightstick_plain,
// and dpad is the synthetic whole D-pad. A bare stick axis (no sign) is the
// positive direction in the pad parser (sign 0 reads value > 0.5), which
// is also how the text label reads it: right for x, down for y, so the
// icon and the label agree. No art, text instead: misc1, the four paddles
// and touchpad, and anything unknown. ZR has its own file; it is never R.
inline std::string ButtonIconFile(const std::string& token) {
    static const char* const kSameName[] = {
        "a", "b", "x", "y", "back", "guide", "start",
        "leftshoulder", "rightshoulder", "lefttrigger", "righttrigger",
        "dpup", "dpdown", "dpleft", "dpright", "dpad",
    };
    for (const char* n : kSameName)
        if (token == n) return token;
    if (token == "leftstick") return "leftstick_press";
    if (token == "rightstick") return "rightstick_press";
    if (token == "leftstick_plain") return "leftstick";
    if (token == "rightstick_plain") return "rightstick";
    std::string base = token;
    char sign = 0;
    if (base.size() > 1 && (base.back() == '+' || base.back() == '-')) {
        sign = base.back();
        base.pop_back();
    }
    if (base == "leftx" || base == "lefty" || base == "rightx" || base == "righty") {
        const bool horizontal = base.back() == 'x';
        const char* direction = horizontal ? (sign == '-' ? "left" : "right")
                                           : (sign == '-' ? "up" : "down");
        return std::string(base[0] == 'l' ? "leftstick_" : "rightstick_") + direction;
    }
    return "";
}

// Cells a binding row shows: two, plus a third only where a third input
// exists. Inputs past the third are counted in the third cell by the
// caller, never hidden.
inline int CellCount(size_t inputs) { return inputs > 2 ? 3 : 2; }

// Close routes for the Controls panel: every live Controls input plus the
// Pixl/Cancel inputs, in order, no duplicates.
inline std::vector<std::string> CloseRoutes(const Bindings& b) {
    std::vector<std::string> out = b[kControls];
    for (const std::string& n : b[kPixl])
        if (!Has(out, n)) out.push_back(n);
    return out;
}

}  // namespace controls_model
