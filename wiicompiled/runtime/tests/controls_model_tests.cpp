// Host tests for the resolved controls model (src/controls_model.h).
// Standalone: c++ -std=c++17 -I src tests/controls_model_tests.cpp -o /tmp/cmt
#include "controls_model.h"

#include <cstdio>

namespace cm = controls_model;
static int failures = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);  \
            ++failures;                                                 \
        }                                                               \
    } while (0)

// Nintendo defaults as the pad table ships them (positional names):
// Jump a,b (printed B,A), Pixl y (X), Flip x (Y), Shake R/ZR,
// Pause start, Controls back/L/ZL.
static cm::Bindings Defaults() {
    cm::Bindings b;
    b[0] = {"lefty-", "dpup"}; b[1] = {"lefty+", "dpdown"};
    b[2] = {"leftx-", "dpleft"}; b[3] = {"leftx+", "dpright"};
    b[4] = {"a", "b"}; b[5] = {"y"}; b[6] = {"x"};
    b[7] = {"rightshoulder", "righttrigger"};
    b[10] = {"start"}; b[11] = {"back", "leftshoulder", "lefttrigger"};
    return b;
}

int main() {
    const cm::Bindings d = Defaults();
    CHECK(cm::LockoutReason(d).empty());
    CHECK(cm::CellCount(d[11].size()) == 3);   // ZL gets its cell
    CHECK(cm::CellCount(d[4].size()) == 2);
    CHECK(cm::CellCount(0) == 2);
    CHECK(cm::CellCount(5) == 3);
    CHECK((cm::CloseRoutes(d) == std::vector<std::string>{"back", "leftshoulder", "lefttrigger", "y"}));

    // Narrowed truth: empty Jump with bound Flip is not a lockout, and the
    // repair must not undo the deliberate unbind.
    { auto b = d; b[4].clear(); CHECK(cm::LockoutReason(b).empty());
      CHECK(cm::Repair(b, d).empty()); CHECK(b[4].empty()); }
    // Empty Shake / Controls stay empty (motion shake is always live).
    { auto b = d; b[7].clear(); b[11].clear(); CHECK(cm::Repair(b, d).empty());
      CHECK(b[7].empty() && b[11].empty());
      CHECK((cm::CloseRoutes(b) == std::vector<std::string>{"y"})); }
    // Both confirm actions empty: repair restores a distinct default.
    { auto b = d; b[4].clear(); b[6].clear(); CHECK(!cm::LockoutReason(b).empty());
      CHECK(!cm::Repair(b, d).empty()); CHECK(cm::LockoutReason(b).empty()); }
    // Cancel empty, Pause empty.
    { auto b = d; b[5].clear(); CHECK(!cm::LockoutReason(b).empty());
      cm::Repair(b, d); CHECK(cm::LockoutReason(b).empty()); }
    { auto b = d; b[10].clear(); CHECK(!cm::LockoutReason(b).empty());
      cm::Repair(b, d); CHECK(b[10] == std::vector<std::string>{"start"}); }
    // Partial overlap: shared input is Back-only, distinct confirm remains.
    { auto b = d; b[5] = {"a"}; CHECK(cm::LockoutReason(b).empty());
      CHECK(!cm::Has(cm::DistinctConfirm(b), "a"));
      CHECK(cm::Has(cm::DistinctConfirm(b), "b")); }
    // Exclusive collision: every confirm input also on Cancel.
    { auto b = d; b[4] = {"a"}; b[6].clear(); b[5] = {"a"};
      CHECK(!cm::LockoutReason(b).empty());
      cm::Repair(b, d); CHECK(cm::LockoutReason(b).empty()); }
    // Restored default would collide: Cancel holds both Jump defaults,
    // Flip default is free, so Flip is the repair.
    { auto b = d; b[4].clear(); b[6].clear(); b[5] = {"a", "b"};
      cm::Repair(b, d); CHECK(cm::LockoutReason(b).empty());
      CHECK(cm::Has(b[6], "x")); }
    // Cancel holds every confirm default: one is handed back to Jump.
    { auto b = d; b[4].clear(); b[6].clear(); b[5] = {"a", "b", "x"};
      cm::Repair(b, d); CHECK(cm::LockoutReason(b).empty()); CHECK(!b[5].empty()); }

    // Validation: bound inputs without art are valid (tags, never not set);
    // unknown names and the unbound word are not inputs.
    for (const char* n : {"leftshoulder", "lefttrigger", "righttrigger", "start", "back",
                          "dpup", "leftx-", "righty+", "leftstick", "rightstick"})
        CHECK(cm::ValidInput(n));
    CHECK(!cm::ValidInput("none"));
    CHECK(!cm::ValidInput("zl"));
    CHECK(!cm::ValidInput(""));
    CHECK((cm::ValidOnly({"a", "bogus", "a", "lefttrigger"}) ==
           std::vector<std::string>{"a", "lefttrigger"}));

    // Kenney icon files: every Nintendo input with truthful art, the
    // synthetic plain sticks and D-pad, and text-only for the rest.
    for (const char* n : {"a", "b", "x", "y", "back", "guide", "start", "leftshoulder",
                          "rightshoulder", "lefttrigger", "righttrigger", "dpup", "dpdown",
                          "dpleft", "dpright", "dpad"})
        CHECK(cm::ButtonIconFile(n) == n);
    CHECK(cm::ButtonIconFile("righttrigger") != cm::ButtonIconFile("rightshoulder"));  // ZR is never R
    // Binding stick tokens are clicks, so press art; seats and Move ask
    // for the plain synthetic tokens.
    CHECK(cm::ButtonIconFile("leftstick") == "leftstick_press");
    CHECK(cm::ButtonIconFile("rightstick") == "rightstick_press");
    CHECK(cm::ButtonIconFile("leftstick_plain") == "leftstick");
    CHECK(cm::ButtonIconFile("rightstick_plain") == "rightstick");
    // Stick directions, signed and bare. Bare is the parser's positive
    // direction and the label's word: right for x, down for y.
    CHECK(cm::ButtonIconFile("leftx-") == "leftstick_left");
    CHECK(cm::ButtonIconFile("leftx+") == "leftstick_right");
    CHECK(cm::ButtonIconFile("leftx") == "leftstick_right");
    CHECK(cm::ButtonIconFile("lefty-") == "leftstick_up");
    CHECK(cm::ButtonIconFile("lefty+") == "leftstick_down");
    CHECK(cm::ButtonIconFile("lefty") == "leftstick_down");
    CHECK(cm::ButtonIconFile("rightx-") == "rightstick_left");
    CHECK(cm::ButtonIconFile("rightx") == "rightstick_right");
    CHECK(cm::ButtonIconFile("righty-") == "rightstick_up");
    CHECK(cm::ButtonIconFile("righty") == "rightstick_down");
    // No vendored art: the caller keeps the text label.
    for (const char* n : {"misc1", "rightpaddle1", "leftpaddle1", "rightpaddle2",
                          "leftpaddle2", "touchpad", "bogus", "", "not set"})
        CHECK(cm::ButtonIconFile(n).empty());
    // Every valid input either has art or is in the named text-only set.
    for (const char* n : {"a", "b", "x", "y", "back", "guide", "start", "leftstick",
                          "rightstick", "leftshoulder", "rightshoulder", "dpup", "dpdown",
                          "dpleft", "dpright", "lefttrigger", "righttrigger", "leftx+", "lefty",
                          "rightx-", "righty"})
        CHECK(!cm::ButtonIconFile(n).empty());

    std::printf(failures ? "%d failures\n" : "controls_model: all checks pass\n", failures);
    return failures ? 1 : 0;
}
