// SDL 3 gamepads for the Switch shim, over libnx HID, with HD rumble. The console's main
// controller (handheld Joy-Cons or player 1: a Pro Controller or paired
// Joy-Cons) is one SDL gamepad, instance 1. The event pump samples it on the
// thread that polls events, queues a button down or up event per change in
// the sample, and the getters read that sample, so any thread may call them.
//
// Buttons map by position, the SDL convention: south is SDL "south" whatever
// letter is printed on it, so Switch B is "south", A is "east", Y is "west" and
// X is "north". Consumers that show a button (prompts, the Controls panel, the
// settings menu's labels) translate the position into the Switch's printed
// letter at that seat. ZL/ZR are the analog-trigger axes (GameCube L/R) and R
// is the right shoulder (GameCube Z).
#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>
#include <switch.h>

#include "sdl3_shim.h"
#include "sdl3_shim_button_edges.h"

#define INSTANCE_ID 1
#define SWITCH_PAD_VENDOR_ID 0x057e
#define PRODUCT_PRO_CONTROLLER 0x2009

struct SDL_Gamepad {
    int player_index;
    SDL_PropertiesID properties;
};

static struct SDL_Gamepad g_gamepad = {.player_index = 0};
static bool g_initialized;
static bool g_connected;
static int g_open;  // open handles: Aurora and the runtime each open the one gamepad
static PadState g_pad;
static Mutex g_lock;
static u64 g_buttons;
static HidAnalogStickState g_sticks[2];
static Sdl3ShimGamepadForm g_form;  // last pump's sample; UNKNOWN until then
static unsigned g_form_generation;

// Six-axis motion: player 1's devices in the pump's priority order (the handheld
// sensor, a Pro Controller, paired Joy-Cons left then right). The pump stashes the
// newest sample from the first connected one; the SDL sensor getters below serve
// it in SDL's units (m/s^2 for the accelerometer, rad/s for the gyroscope).
#define SIXAXIS_HANDLES 4
static HidSixAxisSensorHandle g_sixaxis[SIXAXIS_HANDLES];
static int g_sixaxis_count;
static bool g_imu_enabled;   // an SDL consumer asked for sensor data
static float g_imu_accel[3]; // in g, HID frame (x right, y up, z toward the player)
static float g_imu_gyro[3];  // rad/s, same frame
static u64 g_imu_sampling;   // sampling_number of the stashed sample; 0 = none yet
static Uint64 g_imu_tick;    // SDL_GetTicks() when it was stashed
// Raw gyro measurement probe (issue #13 prep, not a feature): off unless
// UserData/gyro_probe.txt exists at boot. When armed it only logs raw HID
// six-axis samples to stderr; it steers nothing and changes no getter.
static bool g_gyro_probe;
static u64 g_gyro_probe_last[SIXAXIS_HANDLES];
static unsigned g_gyro_probe_lines;
static const char* g_sixaxis_label[SIXAXIS_HANDLES];  // probe: which target each handle came from

// Rumble through HD rumble: handheld Joy-Cons, and player 1's paired
// Joy-Cons or Pro Controller. The pump stops it when its duration ends.
#define VIBRATION_TARGETS 3
static HidVibrationDeviceHandle g_vibration[VIBRATION_TARGETS][2];
static int g_vibration_count[VIBRATION_TARGETS];
static u64 g_rumble_until;  // system tick; 0 when not rumbling

// The native port's debug server (switch/native/source/cos_debug.cpp): its presses and sticks as if
// from the controller; while it runs the controller counts as connected even with none attached
// (docked, Joy-Cons off), or the game would ignore its presses. Weak: the translated port's build
// has no debug server.
__attribute__((weak)) int cos_switch_debug_input(uint64_t* buttons, int32_t sticks[4]);

static const struct {
    SDL_GamepadButton button;
    u64 mask;
} kButtons[] = {
    {SDL_GAMEPAD_BUTTON_SOUTH, HidNpadButton_B},
    {SDL_GAMEPAD_BUTTON_EAST, HidNpadButton_A},
    {SDL_GAMEPAD_BUTTON_WEST, HidNpadButton_Y},
    {SDL_GAMEPAD_BUTTON_NORTH, HidNpadButton_X},
    {SDL_GAMEPAD_BUTTON_BACK, HidNpadButton_Minus},
    {SDL_GAMEPAD_BUTTON_START, HidNpadButton_Plus},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, HidNpadButton_StickL},
    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, HidNpadButton_StickR},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, HidNpadButton_L},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, HidNpadButton_R},
    {SDL_GAMEPAD_BUTTON_DPAD_UP, HidNpadButton_Up},
    {SDL_GAMEPAD_BUTTON_DPAD_DOWN, HidNpadButton_Down},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, HidNpadButton_Left},
    {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, HidNpadButton_Right},
};

void sdl3_shim_gamepad_init(void) {
    if (g_initialized)
        return;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&g_pad);
    static const struct {
        HidNpadIdType id;
        HidNpadStyleTag style;
        int handles;
    } kTargets[VIBRATION_TARGETS] = {
        {HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld, 2},
        {HidNpadIdType_No1, HidNpadStyleTag_NpadJoyDual, 2},
        {HidNpadIdType_No1, HidNpadStyleTag_NpadFullKey, 1},
    };
    bool rumble = false;
    for (int i = 0; i < VIBRATION_TARGETS; ++i) {
        if (R_SUCCEEDED(hidInitializeVibrationDevices(g_vibration[i], kTargets[i].handles,
                                                      kTargets[i].id, kTargets[i].style))) {
            g_vibration_count[i] = kTargets[i].handles;
            rumble = true;
        }
    }
    static const struct {
        HidNpadIdType id;
        HidNpadStyleTag style;
        int handles;
    } kSixAxisTargets[3] = {
        {HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld, 1},
        {HidNpadIdType_No1, HidNpadStyleTag_NpadFullKey, 1},
        {HidNpadIdType_No1, HidNpadStyleTag_NpadJoyDual, 2},
    };
    for (int i = 0; i < 3 && g_sixaxis_count < SIXAXIS_HANDLES; ++i) {
        HidSixAxisSensorHandle handles[2];
        if (R_FAILED(hidGetSixAxisSensorHandles(handles, kSixAxisTargets[i].handles, kSixAxisTargets[i].id,
                                                kSixAxisTargets[i].style)))
            continue;
        for (int h = 0; h < kSixAxisTargets[i].handles && g_sixaxis_count < SIXAXIS_HANDLES; ++h) {
            if (R_SUCCEEDED(hidStartSixAxisSensor(handles[h]))) {
                g_sixaxis_label[g_sixaxis_count] =
                    i == 0 ? "handheld" : i == 1 ? "full-key" : h == 0 ? "joy-dual-0" : "joy-dual-1";
                g_sixaxis[g_sixaxis_count++] = handles[h];
            }
        }
    }
    if (g_sixaxis_count > 0)
        fprintf(stderr, "[switch] six-axis: %d motion sensor(s) started\n", g_sixaxis_count);
    FILE* probe_file = fopen("/switch/spm-nx/UserData/gyro_probe.txt", "r");
    if (probe_file) {
        fclose(probe_file);
        g_gyro_probe = true;
        fprintf(stderr, "[gyro-probe] armed sensors=%d raw HID values, no unit conversion, "
                        "newest sample per pump so sampling gaps are visible, cap=60000 lines\n",
                g_sixaxis_count);
    }
    g_gamepad.properties = SDL_CreateProperties();
    SDL_SetBooleanProperty(g_gamepad.properties, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, rumble);
    SDL_SetBooleanProperty(g_gamepad.properties, SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN, false);
    g_initialized = true;
}

static void queue_device_event(Uint32 type) {
    SDL_Event event;
    memset(&event, 0, sizeof event);
    event.type = type;
    event.gdevice.type = type;
    event.gdevice.timestamp = SDL_GetTicks() * 1000000ULL;
    event.gdevice.which = INSTANCE_ID;
    sdl3_shim_queue_event(&event);
}

// Low band carries the low-frequency motor, high band the high-frequency one,
// at the frequencies the console's own rumble defaults to.
static void send_rumble(float low, float high) {
    HidVibrationValue values[2];
    for (int i = 0; i < 2; ++i) {
        values[i].amp_low = low;
        values[i].freq_low = 160.0f;
        values[i].amp_high = high;
        values[i].freq_high = 320.0f;
    }
    for (int i = 0; i < VIBRATION_TARGETS; ++i) {
        if (g_vibration_count[i] > 0)
            hidSendVibrationValues(g_vibration[i], values, g_vibration_count[i]);
    }
}

// The settings menu opens on F10, a key the console does not have, so a long
// press of Minus stands in for it (the gesture SwitchWaker uses for its own
// menu). A short press must stay the game's Minus, so a press is held back
// until it proves short or long: released under the threshold, it is published
// as a brief press of its own (and the button events below see that same brief
// BACK press); still down at the threshold, the F10 key events are queued
// instead and the press is swallowed for as long as it lasts, events and all.
// Holding Minus again closes the menu, because the queued key toggles it.
#define MINUS_MENU_HOLD_MS 500
#define MINUS_TAP_MS 50

static Uint64 g_minus_since;      // SDL_GetTicks() when the held press began; 0 when up
static bool g_minus_consumed;     // the held press already fired the menu
static Uint64 g_minus_tap_until;  // publish a synthetic short press until this tick

static void queue_key_event(SDL_Scancode scancode, SDL_Keycode key, bool down) {
    SDL_Event event;
    memset(&event, 0, sizeof event);
    event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key.type = event.type;
    event.key.timestamp = SDL_GetTicks() * 1000000ULL;
    event.key.scancode = scancode;
    event.key.key = key;
    event.key.down = down;
    sdl3_shim_queue_event(&event);
}

static void queue_f10_tap(void) {
    queue_key_event(SDL_SCANCODE_F10, SDLK_F10, true);
    queue_key_event(SDL_SCANCODE_F10, SDLK_F10, false);
}

// Runs in the pump with g_lock held; returns the buttons to publish.
static u64 minus_menu_filter(u64 buttons) {
    const Uint64 now = SDL_GetTicks();
    if ((buttons & HidNpadButton_Minus) != 0) {
        if (!g_minus_consumed) {
            if (g_minus_since == 0)
                g_minus_since = now;
            else if (now - g_minus_since >= MINUS_MENU_HOLD_MS) {
                g_minus_consumed = true;
                queue_f10_tap();
            }
        }
    } else {
        // Released short of the threshold: publish the press on its own for
        // long enough that a frame's input latch cannot miss it.
        if (g_minus_since != 0 && !g_minus_consumed)
            g_minus_tap_until = now + MINUS_TAP_MS;
        g_minus_since = 0;
        g_minus_consumed = false;
    }
    buttons &= ~(u64)HidNpadButton_Minus;
    if (now < g_minus_tap_until)
        buttons |= HidNpadButton_Minus;
    return buttons;
}

// There is deliberately no menu navigation filter here: the Switch settings
// menu polls the published sample itself through SDL_GetGamepadButton and
// tracks its own selection, so the pump publishes the pad as sampled. The
// runtime blocks the guest while the menu is open (ApplyInputBlockState).

// Button down and up events, from the same published sample the getters read
// (so the synthetic Minus tap and the debug server's presses count, and a
// swallowed held Minus does not). Only the buttons in kButtons exist as SDL
// buttons: ZL and ZR are the trigger axes, and no Switch button is Guide.
// The edge state itself is in sdl3_shim_button_edges.h: the first sample
// after a controller appears sends nothing, and a disconnect releases
// whatever was held. At most one event per button per pump, against a
// 256-deep queue the consumer drains every poll.
static Sdl3ShimButtonEdges g_button_edges;

static void queue_button_events(u64 published, bool connected) {
    uint64_t effective = 0;
    const uint64_t changed = sdl3_shim_button_edges_update(&g_button_edges, published, connected, &effective);
    for (size_t i = 0; i < sizeof kButtons / sizeof kButtons[0]; ++i) {
        if ((changed & kButtons[i].mask) == 0)
            continue;
        const bool down = (effective & kButtons[i].mask) != 0;
        SDL_Event event;
        memset(&event, 0, sizeof event);
        event.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
        event.gbutton.type = event.type;
        event.gbutton.timestamp = SDL_GetTicks() * 1000000ULL;
        event.gbutton.which = INSTANCE_ID;
        event.gbutton.button = (Uint8)kButtons[i].button;
        event.gbutton.down = down;
        sdl3_shim_queue_event(&event);
    }
}

// The physical form behind the merged pad (sdl3_shim.h). padUpdate merges the
// handheld and player 1 sources into one sample, so each source is asked on
// its own: hidGetNpadStyleSet names the styles HID has assigned to it, and a
// style counts only when its newest state also says connected, so a style
// set left behind by a controller that has gone cannot publish a form. The
// SDL name, type and product below stay the generic Switch controller on
// purpose: consumers pick their button table from those, and the form is
// published only through this API.
typedef size_t (*NpadStates)(HidNpadIdType id, HidNpadCommonState* states, size_t count);

static bool npad_style_connected(HidNpadIdType id, u32 style_set, HidNpadStyleTag style,
                                 NpadStates get_states) {
    if ((style_set & (u32)style) == 0)
        return false;
    HidNpadCommonState state;
    return get_states(id, &state, 1) > 0 &&
           (state.attributes & HidNpadAttribute_IsConnected) != 0;
}

static Sdl3ShimGamepadForm sample_gamepad_form(void) {
    // Player 1 in assignment order: a full or dual assignment is checked
    // before the single-Joy-Con styles, so extra style bits on the same Npad
    // cannot turn a paired controller into a single one. Styles outside the
    // standard set this shim configures (GameCube, generic System and the
    // rest) match nothing here and stay UNKNOWN rather than being renamed.
    static const struct {
        HidNpadStyleTag style;
        Sdl3ShimGamepadForm form;
        NpadStates get_states;
    } kPlayer1Forms[] = {
        {HidNpadStyleTag_NpadFullKey, SDL3_SHIM_GAMEPAD_FORM_FULL_KEY, hidGetNpadStatesFullKey},
        {HidNpadStyleTag_NpadJoyDual, SDL3_SHIM_GAMEPAD_FORM_JOY_DUAL, hidGetNpadStatesJoyDual},
        {HidNpadStyleTag_NpadJoyLeft, SDL3_SHIM_GAMEPAD_FORM_JOY_LEFT, hidGetNpadStatesJoyLeft},
        {HidNpadStyleTag_NpadJoyRight, SDL3_SHIM_GAMEPAD_FORM_JOY_RIGHT,
         hidGetNpadStatesJoyRight},
    };
    const bool handheld = npad_style_connected(
        HidNpadIdType_Handheld, hidGetNpadStyleSet(HidNpadIdType_Handheld),
        HidNpadStyleTag_NpadHandheld, hidGetNpadStatesHandheld);
    Sdl3ShimGamepadForm player1 = SDL3_SHIM_GAMEPAD_FORM_UNKNOWN;
    const u32 player1_styles = hidGetNpadStyleSet(HidNpadIdType_No1);
    for (size_t i = 0; i < sizeof kPlayer1Forms / sizeof kPlayer1Forms[0]; ++i) {
        if (npad_style_connected(HidNpadIdType_No1, player1_styles, kPlayer1Forms[i].style,
                                 kPlayer1Forms[i].get_states)) {
            player1 = kPlayer1Forms[i].form;
            break;
        }
    }
    // Both sources live (attached controls plus a player 1 controller): the
    // pad merges their input, so naming either one would be a guess.
    if (handheld && player1 != SDL3_SHIM_GAMEPAD_FORM_UNKNOWN)
        return SDL3_SHIM_GAMEPAD_FORM_UNKNOWN;
    return handheld ? SDL3_SHIM_GAMEPAD_FORM_HANDHELD : player1;
}

const char* sdl3_shim_gamepad_form_name(Sdl3ShimGamepadForm form) {
    switch (form) {
    case SDL3_SHIM_GAMEPAD_FORM_HANDHELD: return "handheld";
    case SDL3_SHIM_GAMEPAD_FORM_FULL_KEY: return "full-key";
    case SDL3_SHIM_GAMEPAD_FORM_JOY_DUAL: return "joy-dual";
    case SDL3_SHIM_GAMEPAD_FORM_JOY_LEFT: return "joy-left";
    case SDL3_SHIM_GAMEPAD_FORM_JOY_RIGHT: return "joy-right";
    case SDL3_SHIM_GAMEPAD_FORM_UNKNOWN:
    default: return "unknown";
    }
}

// One line per new sampling_number per connected sensor (all sensors, not
// just the first connected one the getters serve, so a paired Joy-Con run
// shows which handle moves). delta_time and angle are logged raw beside
// angular_velocity so units can be settled by integration against a known
// turn, without trusting any notes claim. Pump thread only.
static void gyro_probe_log(Sdl3ShimGamepadForm form) {
    if (!g_gyro_probe)
        return;
    for (int i = 0; i < g_sixaxis_count; ++i) {
        HidSixAxisSensorState state;
        if (hidGetSixAxisSensorStates(g_sixaxis[i], &state, 1) == 0)
            continue;
        if ((state.attributes & HidSixAxisSensorAttribute_IsConnected) == 0)
            continue;
        if (state.sampling_number == g_gyro_probe_last[i])
            continue;
        g_gyro_probe_last[i] = state.sampling_number;
        if (g_gyro_probe_lines >= 60000) {
            if (g_gyro_probe_lines == 60000) {
                ++g_gyro_probe_lines;
                fprintf(stderr, "[gyro-probe] line cap reached, logging stopped\n");
            }
            return;
        }
        ++g_gyro_probe_lines;
        fprintf(stderr,
                "[gyro-probe] tick_ms=%llu form=%s idx=%d label=%s sampling=%llu delta_time=%llu attr=%u "
                "gyro=%.9g,%.9g,%.9g accel=%.9g,%.9g,%.9g angle=%.9g,%.9g,%.9g\n",
                (unsigned long long)SDL_GetTicks(), sdl3_shim_gamepad_form_name(form), i,
                g_sixaxis_label[i] ? g_sixaxis_label[i] : "?",
                (unsigned long long)state.sampling_number, (unsigned long long)state.delta_time,
                (unsigned)state.attributes,
                (double)state.angular_velocity.x, (double)state.angular_velocity.y,
                (double)state.angular_velocity.z, (double)state.acceleration.x,
                (double)state.acceleration.y, (double)state.acceleration.z,
                (double)state.angle.x, (double)state.angle.y, (double)state.angle.z);
    }
}

void sdl3_shim_gamepad_pump(void) {
    if (!g_initialized)
        return;
    mutexLock(&g_lock);
    if (g_rumble_until != 0 && armGetSystemTick() >= g_rumble_until) {
        g_rumble_until = 0;
        send_rumble(0.0f, 0.0f);
    }
    mutexUnlock(&g_lock);
    padUpdate(&g_pad);
    const bool attached = padIsConnected(&g_pad);
    const Sdl3ShimGamepadForm form = sample_gamepad_form();
    bool connected = attached;
    mutexLock(&g_lock);
    const bool form_changed = form != g_form;
    if (form_changed) {
        g_form = form;
        ++g_form_generation;
    }
    u64 buttons = attached ? padGetButtons(&g_pad) : 0;
    g_sticks[0] = padGetStickPos(&g_pad, 0);
    g_sticks[1] = padGetStickPos(&g_pad, 1);
    if (cos_switch_debug_input) {
        int32_t sticks[4] = {g_sticks[0].x, g_sticks[0].y, g_sticks[1].x, g_sticks[1].y};
        if (cos_switch_debug_input(&buttons, sticks))
            connected = true;
        g_sticks[0].x = sticks[0], g_sticks[0].y = sticks[1];
        g_sticks[1].x = sticks[2], g_sticks[1].y = sticks[3];
    }
    g_buttons = minus_menu_filter(buttons);
    const u64 published = g_buttons;
    // Motion, beside the buttons it belongs with: the newest state of the first
    // connected sensor (hidGetSixAxisSensorStates returns newest first, so one
    // state is the latest). A sensor whose sampling number stops advancing goes
    // stale in the getter instead of freezing the remote.
    for (int i = 0; i < g_sixaxis_count; ++i) {
        HidSixAxisSensorState state;
        if (hidGetSixAxisSensorStates(g_sixaxis[i], &state, 1) == 0)
            continue;
        if ((state.attributes & HidSixAxisSensorAttribute_IsConnected) == 0)
            continue;
        if (state.sampling_number != g_imu_sampling) {
            g_imu_sampling = state.sampling_number;
            g_imu_accel[0] = state.acceleration.x;
            g_imu_accel[1] = state.acceleration.y;
            g_imu_accel[2] = state.acceleration.z;
            g_imu_gyro[0] = state.angular_velocity.x;
            g_imu_gyro[1] = state.angular_velocity.y;
            g_imu_gyro[2] = state.angular_velocity.z;
            g_imu_tick = SDL_GetTicks();
        }
        break;
    }
    mutexUnlock(&g_lock);
    gyro_probe_log(form);
    static int s_attached = -1;
    if ((int)attached != s_attached) {
        s_attached = attached;
        fprintf(stderr, "[switch] controller %s (handheld or player 1)\n", attached ? "connected" : "not connected");
    }
    if (form_changed)
        fprintf(stderr, "[switch] controller form %s\n", sdl3_shim_gamepad_form_name(form));
    // Added before any button event, removed after the disconnect's ups.
    const bool was_connected = g_connected;
    if (connected && !was_connected) {
        g_connected = true;
        queue_device_event(SDL_EVENT_GAMEPAD_ADDED);
    }
    queue_button_events(published, connected);
    if (!connected && was_connected) {
        g_connected = false;
        queue_device_event(SDL_EVENT_GAMEPAD_REMOVED);
    }
}

SDL_Gamepad* SDL_OpenGamepad(SDL_JoystickID instance_id) {
    if (instance_id != INSTANCE_ID || !g_connected) {
        sdl3_shim_set_error("no such gamepad");
        return NULL;
    }
    ++g_open;
    return &g_gamepad;
}

void SDL_CloseGamepad(SDL_Gamepad* gamepad) {
    if (gamepad == &g_gamepad && g_open > 0)
        --g_open;
}

bool sdl3_shim_gamepad_connected(void) { return g_connected; }

SDL_Gamepad* sdl3_shim_gamepad_if_open(void) { return g_open > 0 ? &g_gamepad : NULL; }

Sdl3ShimGamepadForm sdl3_shim_gamepad_form(void) {
    mutexLock(&g_lock);
    const Sdl3ShimGamepadForm form = g_form;
    mutexUnlock(&g_lock);
    return form;
}

unsigned sdl3_shim_gamepad_form_generation(void) {
    mutexLock(&g_lock);
    const unsigned generation = g_form_generation;
    mutexUnlock(&g_lock);
    return generation;
}

bool SDL_GetGamepadButton(SDL_Gamepad* gamepad, SDL_GamepadButton button) {
    if (gamepad != &g_gamepad)
        return false;
    mutexLock(&g_lock);
    const u64 buttons = g_buttons;
    mutexUnlock(&g_lock);
    for (size_t i = 0; i < sizeof kButtons / sizeof kButtons[0]; ++i) {
        if (kButtons[i].button == button)
            return (buttons & kButtons[i].mask) != 0;
    }
    return false;
}

static Sint16 stick_axis(s32 value, bool invert) {
    // libnx reports -32767..32767 with up positive; SDL has down positive.
    if (invert)
        value = -value;
    if (value > SDL_JOYSTICK_AXIS_MAX)
        value = SDL_JOYSTICK_AXIS_MAX;
    if (value < SDL_JOYSTICK_AXIS_MIN)
        value = SDL_JOYSTICK_AXIS_MIN;
    return (Sint16)value;
}

Sint16 SDL_GetGamepadAxis(SDL_Gamepad* gamepad, SDL_GamepadAxis axis) {
    if (gamepad != &g_gamepad)
        return 0;
    mutexLock(&g_lock);
    const u64 buttons = g_buttons;
    const HidAnalogStickState left = g_sticks[0];
    const HidAnalogStickState right = g_sticks[1];
    mutexUnlock(&g_lock);
    switch (axis) {
    case SDL_GAMEPAD_AXIS_LEFTX: return stick_axis(left.x, false);
    case SDL_GAMEPAD_AXIS_LEFTY: return stick_axis(left.y, true);
    case SDL_GAMEPAD_AXIS_RIGHTX: return stick_axis(right.x, false);
    case SDL_GAMEPAD_AXIS_RIGHTY: return stick_axis(right.y, true);
    // ZL and ZR are digital; report them fully pressed or released.
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
        return (buttons & HidNpadButton_ZL) != 0 ? SDL_JOYSTICK_AXIS_MAX : 0;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
        return (buttons & HidNpadButton_ZR) != 0 ? SDL_JOYSTICK_AXIS_MAX : 0;
    default: return 0;
    }
}

SDL_JoystickID SDL_GetGamepadID(SDL_Gamepad* gamepad) {
    return gamepad == &g_gamepad ? INSTANCE_ID : 0;
}

// The gamepad is its own joystick handle.
SDL_Joystick* SDL_GetGamepadJoystick(SDL_Gamepad* gamepad) { return (SDL_Joystick*)gamepad; }

SDL_JoystickID SDL_GetJoystickID(SDL_Joystick* joystick) {
    return (void*)joystick == (void*)&g_gamepad ? INSTANCE_ID : 0;
}

const char* SDL_GetGamepadName(SDL_Gamepad* gamepad) {
    return gamepad == &g_gamepad ? "Switch Controller" : NULL;
}

Uint16 SDL_GetGamepadVendor(SDL_Gamepad* gamepad) {
    return gamepad == &g_gamepad ? SWITCH_PAD_VENDOR_ID : 0;
}

Uint16 SDL_GetGamepadProduct(SDL_Gamepad* gamepad) {
    return gamepad == &g_gamepad ? PRODUCT_PRO_CONTROLLER : 0;
}

SDL_GamepadType SDL_GetGamepadType(SDL_Gamepad* gamepad) {
    return gamepad == &g_gamepad ? SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO : SDL_GAMEPAD_TYPE_UNKNOWN;
}

SDL_PropertiesID SDL_GetGamepadProperties(SDL_Gamepad* gamepad) {
    return gamepad == &g_gamepad ? g_gamepad.properties : 0;
}

int SDL_GetGamepadPlayerIndex(SDL_Gamepad* gamepad) {
    return gamepad == &g_gamepad ? g_gamepad.player_index : -1;
}

bool SDL_SetGamepadPlayerIndex(SDL_Gamepad* gamepad, int player_index) {
    if (gamepad != &g_gamepad)
        return false;
    g_gamepad.player_index = player_index;
    return true;
}

const char* SDL_GetGamepadSerial(SDL_Gamepad* gamepad) {
    (void)gamepad;
    return NULL;
}

SDL_PowerState SDL_GetGamepadPowerInfo(SDL_Gamepad* gamepad, int* percent) {
    (void)gamepad;
    if (percent != NULL)
        *percent = -1;
    return SDL_POWERSTATE_UNKNOWN;
}

SDL_PowerState SDL_GetJoystickPowerInfo(SDL_Joystick* joystick, int* percent) {
    return SDL_GetGamepadPowerInfo((SDL_Gamepad*)joystick, percent);
}

// SDL's GUID layout: bus, CRC, vendor, 0, product, 0, version, driver bytes.
SDL_GUID SDL_GetGamepadGUIDForID(SDL_JoystickID instance_id) {
    SDL_GUID guid;
    memset(&guid, 0, sizeof guid);
    if (instance_id == INSTANCE_ID) {
        guid.data[4] = SWITCH_PAD_VENDOR_ID & 0xff;
        guid.data[5] = SWITCH_PAD_VENDOR_ID >> 8;
        guid.data[8] = PRODUCT_PRO_CONTROLLER & 0xff;
        guid.data[9] = PRODUCT_PRO_CONTROLLER >> 8;
    }
    return guid;
}

void SDL_GetJoystickGUIDInfo(SDL_GUID guid, Uint16* vendor, Uint16* product, Uint16* version,
                             Uint16* crc16) {
    if (vendor != NULL)
        *vendor = (Uint16)(guid.data[4] | guid.data[5] << 8);
    if (product != NULL)
        *product = (Uint16)(guid.data[8] | guid.data[9] << 8);
    if (version != NULL)
        *version = (Uint16)(guid.data[12] | guid.data[13] << 8);
    if (crc16 != NULL)
        *crc16 = (Uint16)(guid.data[2] | guid.data[3] << 8);
}

const char* SDL_GetGamepadStringForButton(SDL_GamepadButton button) {
    static const char* const kNames[SDL_GAMEPAD_BUTTON_COUNT] = {
        [SDL_GAMEPAD_BUTTON_SOUTH] = "a",
        [SDL_GAMEPAD_BUTTON_EAST] = "b",
        [SDL_GAMEPAD_BUTTON_WEST] = "x",
        [SDL_GAMEPAD_BUTTON_NORTH] = "y",
        [SDL_GAMEPAD_BUTTON_BACK] = "back",
        [SDL_GAMEPAD_BUTTON_GUIDE] = "guide",
        [SDL_GAMEPAD_BUTTON_START] = "start",
        [SDL_GAMEPAD_BUTTON_LEFT_STICK] = "leftstick",
        [SDL_GAMEPAD_BUTTON_RIGHT_STICK] = "rightstick",
        [SDL_GAMEPAD_BUTTON_LEFT_SHOULDER] = "leftshoulder",
        [SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER] = "rightshoulder",
        [SDL_GAMEPAD_BUTTON_DPAD_UP] = "dpup",
        [SDL_GAMEPAD_BUTTON_DPAD_DOWN] = "dpdown",
        [SDL_GAMEPAD_BUTTON_DPAD_LEFT] = "dpleft",
        [SDL_GAMEPAD_BUTTON_DPAD_RIGHT] = "dpright",
        [SDL_GAMEPAD_BUTTON_MISC1] = "misc1",
    };
    if (button < 0 || button >= SDL_GAMEPAD_BUTTON_COUNT)
        return NULL;
    return kNames[button];
}

const char* SDL_GetGamepadStringForAxis(SDL_GamepadAxis axis) {
    static const char* const kNames[SDL_GAMEPAD_AXIS_COUNT] = {
        [SDL_GAMEPAD_AXIS_LEFTX] = "leftx",
        [SDL_GAMEPAD_AXIS_LEFTY] = "lefty",
        [SDL_GAMEPAD_AXIS_RIGHTX] = "rightx",
        [SDL_GAMEPAD_AXIS_RIGHTY] = "righty",
        [SDL_GAMEPAD_AXIS_LEFT_TRIGGER] = "lefttrigger",
        [SDL_GAMEPAD_AXIS_RIGHT_TRIGGER] = "righttrigger",
    };
    if (axis < 0 || axis >= SDL_GAMEPAD_AXIS_COUNT)
        return NULL;
    return kNames[axis];
}

bool SDL_RumbleGamepad(SDL_Gamepad* gamepad, Uint16 low_frequency_rumble,
                       Uint16 high_frequency_rumble, Uint32 duration_ms) {
    if (gamepad != &g_gamepad)
        return false;
    mutexLock(&g_lock);
    // As in SDL, zero intensity stops and a zero duration rumbles until the
    // next call (Aurora's PAD_MOTOR_RUMBLE asks for exactly that).
    send_rumble(low_frequency_rumble / 65535.0f, high_frequency_rumble / 65535.0f);
    const bool off = low_frequency_rumble == 0 && high_frequency_rumble == 0;
    g_rumble_until = off || duration_ms == 0
                         ? 0
                         : armGetSystemTick() + armNsToTicks((u64)duration_ms * 1000000ULL);
    mutexUnlock(&g_lock);
    return true;
}

// No LED yet. Motion sensors are real: see the six-axis block at the top.

bool SDL_SetGamepadLED(SDL_Gamepad* gamepad, Uint8 red, Uint8 green, Uint8 blue) {
    (void)gamepad;
    (void)red;
    (void)green;
    (void)blue;
    return false;
}

bool SDL_GamepadHasSensor(SDL_Gamepad* gamepad, SDL_SensorType type) {
    if (gamepad != &g_gamepad)
        return false;
    return g_sixaxis_count > 0 && (type == SDL_SENSOR_ACCEL || type == SDL_SENSOR_GYRO);
}

bool SDL_SetGamepadSensorEnabled(SDL_Gamepad* gamepad, SDL_SensorType type, bool enabled) {
    if (!SDL_GamepadHasSensor(gamepad, type))
        return false;
    // HID starts the accelerometer and gyroscope together, so one flag serves both.
    mutexLock(&g_lock);
    g_imu_enabled = enabled;
    mutexUnlock(&g_lock);
    return true;
}

bool SDL_GetGamepadSensorData(SDL_Gamepad* gamepad, SDL_SensorType type, float* data,
                              int num_values) {
    if (data == NULL || num_values < 3 || !SDL_GamepadHasSensor(gamepad, type))
        return false;
    mutexLock(&g_lock);
    // Fresh means: enabled, at least one sample seen, and its sampling number
    // advanced within the last 100 ms.
    const bool fresh = g_imu_enabled && g_imu_sampling != 0 && SDL_GetTicks() - g_imu_tick <= 100;
    const float* src = type == SDL_SENSOR_ACCEL ? g_imu_accel : g_imu_gyro;
    const float v[3] = {src[0], src[1], src[2]};
    mutexUnlock(&g_lock);
    if (!fresh)
        return false;
    if (type == SDL_SENSOR_ACCEL) {
        // HID reports g; SDL wants m/s^2 (SDL_STANDARD_GRAVITY).
        data[0] = v[0] * 9.80665f;
        data[1] = v[1] * 9.80665f;
        data[2] = v[2] * 9.80665f;
    } else {
        data[0] = v[0];
        data[1] = v[1];
        data[2] = v[2];
    }
    return true;
}
