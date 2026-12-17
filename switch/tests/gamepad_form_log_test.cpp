// Host test for the SDL shim's controller form decision and its logging
// tracker. No guest, no libnx, no SDL: the header is pure.
//   c++ -std=c++17 -Wall -Wextra switch/tests/gamepad_form_log_test.cpp -o /tmp/gamepad-form-log-test
#include <cstdio>

#include "../sdl3_shim/sdl3_shim_gamepad_form.h"

namespace {
int failures = 0;
int checks = 0;
void Check(bool ok, const char* what) {
    ++checks;
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

constexpr uint32_t kHandheld = SDL3_SHIM_GAMEPAD_FORM_CHECK_HANDHELD;
constexpr uint32_t kFullKey = SDL3_SHIM_GAMEPAD_FORM_CHECK_FULL_KEY;
constexpr uint32_t kJoyDual = SDL3_SHIM_GAMEPAD_FORM_CHECK_JOY_DUAL;
constexpr uint32_t kJoyLeft = SDL3_SHIM_GAMEPAD_FORM_CHECK_JOY_LEFT;
constexpr uint32_t kJoyRight = SDL3_SHIM_GAMEPAD_FORM_CHECK_JOY_RIGHT;

// A sample the way the pump builds one: the form decided from the
// connected mask, the raw facts riding beside it. The style sets here
// are stand-ins (the header never reads them); only whether they change
// matters.
Sdl3ShimGamepadFormSample Sample(bool attached, uint32_t handheld_styles, uint32_t player1_styles,
                                 uint32_t state_mask, uint32_t connected_mask) {
    Sdl3ShimGamepadFormSample sample;
    sample.form = sdl3_shim_gamepad_form_decide(connected_mask);
    sample.attached = attached;
    sample.handheld_styles = handheld_styles;
    sample.player1_styles = player1_styles;
    sample.state_mask = state_mask;
    sample.connected_mask = connected_mask;
    return sample;
}

bool Logs(Sdl3ShimGamepadFormLog* log, const Sdl3ShimGamepadFormSample& sample) {
    return sdl3_shim_gamepad_form_log_update(log, &sample);
}
}  // namespace

int main() {
    // The decision: each form alone, and nothing checked at all.
    Check(sdl3_shim_gamepad_form_decide(0) == SDL3_SHIM_GAMEPAD_FORM_UNKNOWN, "form none unknown");
    Check(sdl3_shim_gamepad_form_decide(kHandheld) == SDL3_SHIM_GAMEPAD_FORM_HANDHELD,
          "form handheld");
    Check(sdl3_shim_gamepad_form_decide(kFullKey) == SDL3_SHIM_GAMEPAD_FORM_FULL_KEY,
          "form full-key");
    Check(sdl3_shim_gamepad_form_decide(kJoyDual) == SDL3_SHIM_GAMEPAD_FORM_JOY_DUAL,
          "form joy-dual");
    Check(sdl3_shim_gamepad_form_decide(kJoyLeft) == SDL3_SHIM_GAMEPAD_FORM_JOY_LEFT,
          "form joy-left");
    Check(sdl3_shim_gamepad_form_decide(kJoyRight) == SDL3_SHIM_GAMEPAD_FORM_JOY_RIGHT,
          "form joy-right");

    // Assignment order: the first connected player 1 style wins, however
    // many extra bits the same Npad carries.
    Check(sdl3_shim_gamepad_form_decide(kFullKey | kJoyDual | kJoyLeft | kJoyRight) ==
              SDL3_SHIM_GAMEPAD_FORM_FULL_KEY,
          "priority full-key over the rest");
    Check(sdl3_shim_gamepad_form_decide(kJoyDual | kJoyLeft | kJoyRight) ==
              SDL3_SHIM_GAMEPAD_FORM_JOY_DUAL,
          "priority joy-dual over singles");
    Check(sdl3_shim_gamepad_form_decide(kJoyLeft | kJoyRight) == SDL3_SHIM_GAMEPAD_FORM_JOY_LEFT,
          "priority joy-left over joy-right");

    // Both sources live has no single form, whichever player 1 style it is.
    Check(sdl3_shim_gamepad_form_decide(kHandheld | kFullKey) == SDL3_SHIM_GAMEPAD_FORM_UNKNOWN,
          "both live full-key unknown");
    Check(sdl3_shim_gamepad_form_decide(kHandheld | kJoyDual) == SDL3_SHIM_GAMEPAD_FORM_UNKNOWN,
          "both live joy-dual unknown");
    Check(sdl3_shim_gamepad_form_decide(kHandheld | kJoyRight) == SDL3_SHIM_GAMEPAD_FORM_UNKNOWN,
          "both live single unknown");

    // The case the old change-only log could never show: UNKNOWN from the
    // first pump on, merged pad connected all the same.
    Sdl3ShimGamepadFormLog log = {};
    const Sdl3ShimGamepadFormSample unknown = Sample(true, 0, 0, 0, 0);
    Check(unknown.form == SDL3_SHIM_GAMEPAD_FORM_UNKNOWN, "first sample is unknown");
    Check(Logs(&log, unknown), "first unknown logs");
    Check(!Logs(&log, unknown), "repeat unknown does not log");
    Check(!Logs(&log, unknown), "steady unknown stays quiet");

    // A raw fact moving under an unchanged UNKNOWN logs once each time:
    // a style bit arriving, its state read starting to answer, and the
    // merged pad going away.
    Check(Logs(&log, Sample(true, 0, 0x1, 0, 0)), "player1 style bit while unknown logs");
    Check(!Logs(&log, Sample(true, 0, 0x1, 0, 0)), "that sample repeated does not log");
    Check(Logs(&log, Sample(true, 0, 0x1, kFullKey, 0)),
          "state without IsConnected while unknown logs");
    Check(Logs(&log, Sample(true, 0x2, 0x1, kFullKey, 0)), "handheld style bit while unknown logs");
    Check(Logs(&log, Sample(false, 0x2, 0x1, kFullKey, 0)), "attached change while unknown logs");
    Check(!Logs(&log, Sample(false, 0x2, 0x1, kFullKey, 0)), "steady again stays quiet");

    // A form arriving, holding, and going both-live: one line per move,
    // the both-live UNKNOWN included.
    Check(Logs(&log, Sample(true, 0, 0x1, kFullKey, kFullKey)), "full-key arriving logs");
    Check(!Logs(&log, Sample(true, 0, 0x1, kFullKey, kFullKey)), "steady full-key does not log");
    const Sdl3ShimGamepadFormSample both =
        Sample(true, 0x2, 0x1, kHandheld | kFullKey, kHandheld | kFullKey);
    Check(both.form == SDL3_SHIM_GAMEPAD_FORM_UNKNOWN, "both-live sample is unknown");
    Check(Logs(&log, both), "going both-live logs");
    Check(!Logs(&log, both), "steady both-live does not log");
    Check(Logs(&log, Sample(true, 0x2, 0, kHandheld, kHandheld)), "back to handheld logs");

    // The connected mask alone moving (a second player 1 style saying
    // connected under the same decided form) is still a new tuple.
    Sdl3ShimGamepadFormLog mask_log = {};
    Check(Logs(&mask_log, Sample(true, 0, 0x5, kFullKey | kJoyDual, kFullKey)),
          "first full-key logs");
    Check(Logs(&mask_log, Sample(true, 0, 0x5, kFullKey | kJoyDual, kFullKey | kJoyDual)),
          "connected mask change under same form logs");
    Check(!Logs(&mask_log, Sample(true, 0, 0x5, kFullKey | kJoyDual, kFullKey | kJoyDual)),
          "same tuple again does not log");

    // A first sample that is a named form logs too, and a fresh tracker
    // owes its first line whatever it is.
    Sdl3ShimGamepadFormLog fresh = {};
    Check(Logs(&fresh, Sample(true, 0x2, 0, kHandheld, kHandheld)), "first handheld logs");
    Sdl3ShimGamepadFormLog empty = {};
    Check(Logs(&empty, Sample(false, 0, 0, 0, 0)), "first nothing-attached logs");
    Check(!Logs(&empty, Sample(false, 0, 0, 0, 0)), "still nothing attached does not log");

    if (failures)
        std::printf("%d of %d checks failed\n", failures, checks);
    else
        std::printf("gamepad_form_log: all %d checks pass\n", checks);
    return failures ? 1 : 0;
}
