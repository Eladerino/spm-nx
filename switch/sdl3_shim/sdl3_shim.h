// Internal interfaces between the parts of the Switch SDL 3 shim.
#pragma once

#include <SDL3/SDL.h>

#include "sdl3_shim_gamepad_form.h"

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

// The physical form feeding the one gamepad (Sdl3ShimGamepadForm, in
// sdl3_shim_gamepad_form.h with the decision and its logging tracker).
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
