// Internal interfaces between the parts of the Switch SDL 3 shim.
#pragma once

#include <SDL3/SDL.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SDL3_SHIM_WIDTH 1280
#define SDL3_SHIM_HEIGHT 720

void sdl3_shim_set_error(const char* format, ...);

// Gamepad: configures libnx input once; pump samples it and queues
// SDL_EVENT_GAMEPAD_ADDED/REMOVED when the controller appears or goes.
void sdl3_shim_gamepad_init(void);
void sdl3_shim_gamepad_pump(void);
// The one gamepad's state for the joystick-style calls (sdl3_shim_wiicompiled.c).
bool sdl3_shim_gamepad_connected(void);
SDL_Gamepad* sdl3_shim_gamepad_if_open(void);

// The physical form feeding the one gamepad, sampled from libnx HID on every
// pump (the Npad style set of the handheld and player 1 sources the pad
// merges, each checked against that style's connected state; never inferred
// from touch, docking or the SDL identity, which stays the generic Switch
// controller). UNKNOWN before the first pump, when no standard controller is
// connected (debug-server input alone, or a non-standard style only), and
// when the handheld controls and a player 1 controller are connected at
// once, because the merged pad then has no single form. JOY_LEFT and
// JOY_RIGHT only report what HID says: the shim has no single-Joy-Con map,
// rumble or sensor path, so they are not a support claim.
typedef enum Sdl3ShimGamepadForm {
    SDL3_SHIM_GAMEPAD_FORM_UNKNOWN = 0,
    SDL3_SHIM_GAMEPAD_FORM_HANDHELD,  // attached or built-in controls
    SDL3_SHIM_GAMEPAD_FORM_FULL_KEY,  // HID FullKey style (Pro Controller)
    SDL3_SHIM_GAMEPAD_FORM_JOY_DUAL,  // paired Joy-Cons as player 1
    SDL3_SHIM_GAMEPAD_FORM_JOY_LEFT,  // single left Joy-Con as player 1
    SDL3_SHIM_GAMEPAD_FORM_JOY_RIGHT, // single right Joy-Con as player 1
} Sdl3ShimGamepadForm;

// Any thread may call these; they read the last pump's sample.
Sdl3ShimGamepadForm sdl3_shim_gamepad_form(void);
// Starts at 0 and rises by one each time the sampled form changes, so a
// consumer can notice a change without an SDL event of its own.
unsigned sdl3_shim_gamepad_form_generation(void);
// A stable short name for logs ("unknown", "handheld", "full-key",
// "joy-dual", "joy-left", "joy-right"); never NULL.
const char* sdl3_shim_gamepad_form_name(Sdl3ShimGamepadForm form);

// Queues an event for SDL_PollEvent after running the event watches.
void sdl3_shim_queue_event(const SDL_Event* event);
// Queues SDL_EVENT_QUIT once, from any thread (the applet exit request).
void sdl3_shim_request_quit(void);

#ifdef __cplusplus
}
#endif
