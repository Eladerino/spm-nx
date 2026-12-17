#ifndef SDL3_SHIM_GAMEPAD_FORM_H
#define SDL3_SHIM_GAMEPAD_FORM_H

#include <stdbool.h>
#include <stdint.h>

// The physical form behind the gamepad pump (sdl3_shim_gamepad.c), kept
// free of libnx and SDL so a host test can cover the decision and its
// logging (switch/tests/gamepad_form_log_test.cpp). The pump does the HID
// reads and hands this header the raw result; nothing here talks to the
// console.
//
// The form is sampled from libnx HID on every pump (the Npad style set of
// the handheld and player 1 sources the pad merges, each checked against
// that style's connected state; never inferred from touch, docking or the
// SDL identity, which stays the generic Switch controller). UNKNOWN before
// the first pump, when no standard controller is connected (debug-server
// input alone, or a non-standard style only), and when the handheld
// controls and a player 1 controller are connected at once, because the
// merged pad then has no single form. JOY_LEFT and JOY_RIGHT only report
// what HID says: the shim has no single-Joy-Con map, rumble or sensor
// path, so they are not a support claim.
typedef enum Sdl3ShimGamepadForm {
    SDL3_SHIM_GAMEPAD_FORM_UNKNOWN = 0,
    SDL3_SHIM_GAMEPAD_FORM_HANDHELD,  // attached or built-in controls
    SDL3_SHIM_GAMEPAD_FORM_FULL_KEY,  // HID FullKey style (Pro Controller)
    SDL3_SHIM_GAMEPAD_FORM_JOY_DUAL,  // paired Joy-Cons as player 1
    SDL3_SHIM_GAMEPAD_FORM_JOY_LEFT,  // single left Joy-Con as player 1
    SDL3_SHIM_GAMEPAD_FORM_JOY_RIGHT, // single right Joy-Con as player 1
} Sdl3ShimGamepadForm;

// One bit per style the pump checks, in the masks below. These are this
// header's own bits, not the HID style tags (the raw style sets ride in
// the sample beside them), so the log can name a checked style without
// the reader needing libnx's numbering for two different things.
#define SDL3_SHIM_GAMEPAD_FORM_CHECK_HANDHELD (1u << 0)
#define SDL3_SHIM_GAMEPAD_FORM_CHECK_FULL_KEY (1u << 1)
#define SDL3_SHIM_GAMEPAD_FORM_CHECK_JOY_DUAL (1u << 2)
#define SDL3_SHIM_GAMEPAD_FORM_CHECK_JOY_LEFT (1u << 3)
#define SDL3_SHIM_GAMEPAD_FORM_CHECK_JOY_RIGHT (1u << 4)

// One pump sample: the decided form and every raw fact it was decided
// from. A style reaches state_mask only when its bit was in its source's
// style set and the newest-state read returned a state, and
// connected_mask only when that state also carried IsConnected, so the
// cases behind UNKNOWN stay apart in the log: both sources live, a style
// bit missing, an empty state read, and a state without IsConnected.
typedef struct {
    Sdl3ShimGamepadForm form;
    bool attached;            // the merged pad said connected
    uint32_t handheld_styles; // raw HID style set, handheld source
    uint32_t player1_styles;  // raw HID style set, player 1
    uint32_t state_mask;      // checked styles that returned a state
    uint32_t connected_mask;  // of those, the ones saying IsConnected
} Sdl3ShimGamepadFormSample;

// Player 1 in assignment order: a full or dual assignment wins over the
// single-Joy-Con styles, so extra style bits on the same Npad cannot turn
// a paired controller into a single one. Styles outside the standard set
// the shim configures (GameCube, generic System and the rest) are never
// checked, so they set no bit here and stay UNKNOWN rather than being
// renamed. Both sources live (attached controls plus a player 1
// controller) is UNKNOWN too: the pad merges their input, so naming
// either one would be a guess.
static inline Sdl3ShimGamepadForm sdl3_shim_gamepad_form_decide(uint32_t connected_mask) {
    static const struct {
        uint32_t check;
        Sdl3ShimGamepadForm form;
    } kPlayer1Forms[] = {
        {SDL3_SHIM_GAMEPAD_FORM_CHECK_FULL_KEY, SDL3_SHIM_GAMEPAD_FORM_FULL_KEY},
        {SDL3_SHIM_GAMEPAD_FORM_CHECK_JOY_DUAL, SDL3_SHIM_GAMEPAD_FORM_JOY_DUAL},
        {SDL3_SHIM_GAMEPAD_FORM_CHECK_JOY_LEFT, SDL3_SHIM_GAMEPAD_FORM_JOY_LEFT},
        {SDL3_SHIM_GAMEPAD_FORM_CHECK_JOY_RIGHT, SDL3_SHIM_GAMEPAD_FORM_JOY_RIGHT},
    };
    Sdl3ShimGamepadForm player1 = SDL3_SHIM_GAMEPAD_FORM_UNKNOWN;
    for (unsigned i = 0; i < sizeof kPlayer1Forms / sizeof kPlayer1Forms[0]; ++i) {
        if ((connected_mask & kPlayer1Forms[i].check) != 0) {
            player1 = kPlayer1Forms[i].form;
            break;
        }
    }
    const bool handheld = (connected_mask & SDL3_SHIM_GAMEPAD_FORM_CHECK_HANDHELD) != 0;
    if (handheld && player1 != SDL3_SHIM_GAMEPAD_FORM_UNKNOWN)
        return SDL3_SHIM_GAMEPAD_FORM_UNKNOWN;
    return handheld ? SDL3_SHIM_GAMEPAD_FORM_HANDHELD : player1;
}

// When the pump logs a sample. The first sample always logs: the form
// starts UNKNOWN, so a change-only log could never show a session that
// is UNKNOWN from the first pump on, which is exactly the case that
// needs a line. After that a line is owed only when the whole diagnostic
// tuple changes, so a raw fact moving under an unchanged form (a style
// bit arriving while UNKNOWN, a state read starting to answer) logs
// once and a steady controller stays quiet.
typedef struct {
    Sdl3ShimGamepadFormSample previous;
    bool primed;
} Sdl3ShimGamepadFormLog;

// Returns whether this sample should be logged, and remembers it either
// way it is the newest one seen.
static inline bool sdl3_shim_gamepad_form_log_update(Sdl3ShimGamepadFormLog* log,
                                                      const Sdl3ShimGamepadFormSample* sample) {
    const Sdl3ShimGamepadFormSample* previous = &log->previous;
    const bool changed = !log->primed || sample->form != previous->form ||
                         sample->attached != previous->attached ||
                         sample->handheld_styles != previous->handheld_styles ||
                         sample->player1_styles != previous->player1_styles ||
                         sample->state_mask != previous->state_mask ||
                         sample->connected_mask != previous->connected_mask;
    log->previous = *sample;
    log->primed = true;
    return changed;
}

#endif
