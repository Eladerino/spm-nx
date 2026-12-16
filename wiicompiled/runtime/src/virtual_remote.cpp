#include "virtual_remote.h"

#include "display_settings.h"
#include "input_bindings.h"
#include "keybinds.h"
#include "pad_binding_migration.h"
#include "runtime_config.h"
#include "memory.h"
#include "runtime_log.h"
#include "save_state.h"
#include "settings_overlay.h"
#include "spm_radial.h"
#include "wii_remote_input.h"

#include <aurora/aurora.h>

#include <dolphin/pad.h>
#include <dolphin/gx/GXAurora.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_touch.h>
#include <SDL3/SDL_video.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// The Touch Tippi log ("touchlog" in dk_diag.txt, armed through spm_touch_log_set). The
// touch mapping was calibrated by judging where the cursor sat under a finger, and the
// game's own step from KPAD position to on-screen pointer (wpadMain) is not decompiled,
// so its gain could only be guessed. Each line records the finger next to the position
// the port fed the game and the game's results read back from wpadmgr: its copy of the
// KPAD position and the pointer it derived. A slow drag across the panel then measures
// that step directly; switch/scripts/touch-fit.py does the fit.
namespace {
std::atomic<bool> g_touchLog{false};
}  // namespace

extern "C" void spm_touch_log_set(bool enabled) { g_touchLog.store(enabled, std::memory_order_relaxed); }

namespace VirtualRemote {
namespace {

// WPAD_BUTTON_* bits as the game reads them from KPADStatus.hold.
constexpr uint32_t kWpadLeft = 0x0001, kWpadRight = 0x0002, kWpadDown = 0x0004, kWpadUp = 0x0008,
                   kWpadPlus = 0x0010, kWpadTwo = 0x0100, kWpadOne = 0x0200, kWpadA = 0x0800,
                   kWpadMinus = 0x1000;

// The remote's D-pad by screen direction. Held sideways with the D-pad under the left thumb, the
// pad's "up" arrow points left, "right" points up, "down" points right and "left" points down.
constexpr uint32_t kScreenLeft = kWpadUp, kScreenRight = kWpadDown, kScreenUp = kWpadRight,
                   kScreenDown = kWpadLeft;

// What the game's motion code looks for (dGameKeyCore_c::setShakeY and the tilt code after
// setConfigKey): a shake is acc.y changing by at least 0.28 g between consecutive frames on four
// frames (gaps of up to two allowed), then a five-frame cool-down; the tilt angle is -acc.z, through
// KPAD's acc_vertical, at 16384 angle units per g. Super Paper Mario (wpadMain 0x80234528, check
// 0x80235180) instead averages acc.y over four frames at a time and wants a dip then a steep rise
// (at least 1 g, 0.75 g per four frames); a swing flipping every frame averages to nothing there. So a
// shake is one flick, added to rest acc.y: a quick dip, a steep rise, back to rest. All but one frame
// change by at least 0.6 g, for the frame-to-frame check. Holding the button keeps flicking. The action commands
// ("Shake up and down!", "Shake to recover!") want a hard shake: at half this size the item meter didn't move at
// all, at three quarters it filled (tested with Thunder Rage in 1-1, the input script's SHAKE).
constexpr float kShakeFlickG[] = {-1.6f, -4.4f, -1.2f, 0.8f, 2.8f, 4.8f, 4.8f, 2.4f, 0.0f};
constexpr int kShakeFrames = static_cast<int>(std::size(kShakeFlickG));
constexpr float kMaxTiltRadians = 0.7853982f;  // 45 degrees
constexpr float kTiltFollow = 0.3f;            // share of the way to the requested tilt per frame
constexpr float kTiltDeadZone = 0.25f;         // of the right stick's travel
constexpr int kStickThreshold = 48;            // of aurora's +-127 stick range
constexpr float kDiagonalSlope = 0.4142136f;   // tan(22.5 degrees): eight-way stick sectors
constexpr int kTriggerThreshold = 128;         // of 255
// aurora's PADRead polls SDL; the game probes and reads all four channels each frame.
constexpr uint64_t kPadRefreshNs = 4'000'000;

struct Intent {
    uint32_t buttons = 0;  // WPAD bits, already in the sideways layout
    bool shake = false;
    float tilt = 0.0f;     // -1 counter-clockwise (left) .. 1 clockwise (right)
    // Player 1's real accelerometer, when the pad has a live one: the gravity
    // direction in the sideways remote's frame, in g (rest 0, -1, 0). Filled by
    // GamepadIntent from the SDL sensor; hasImu false means no live sample.
    bool hasImu = false;
    float imu[3] = {0.0f, 0.0f, 0.0f};
};

struct Motion {
    int shakeFrame = kShakeFrames;  // the flick's next frame; kShakeFrames = at rest
    float tilt = 0.0f;
};

// Written by the Android UI thread (SetTouchState), read on the guest thread. The *SinceRead
// latches keep a press shorter than one 60 Hz input read (a quick tap) visible for one read.
std::atomic<uint32_t> g_touchButtons{0};
std::atomic<uint32_t> g_touchButtonsSinceRead{0};
std::atomic<uint32_t> g_lastButtons{0};  // player 1's WPAD buttons from the last Sample (LastButtons)
std::atomic<bool> g_touchShake{false};
std::atomic<bool> g_touchShakeSinceRead{false};
std::atomic<float> g_touchTilt{0.0f};

// The Touch Tippi calibration (the touch block in UpdatePointer): per-mille scales the
// feed applies to the pointer position before the game's own pointer conversion sees
// it, pre-compensating that conversion's gain. X is the value fitted on hardware
// (Nov 11, 2026: the guest's X gain measured 1.70-1.83 across two passes, and 575 was
// flown and validated in the same session); Y is the provisional fit from the same
// session's single off-centre hold (guest gain about 1.89, cancelling scale about 529),
// so 525 is the candidate until a confirmation pass measures Y properly. The frontend
// sets both from dk_diag.txt at boot (spm_touch_xscale_set / spm_touch_yscale_set,
// device.cpp); the compiled-in values here are the candidate calibration, so a boot
// whose file names neither line runs it as-is. Read on every touch sample.
std::atomic<int> g_touchXScalePermille{575};
std::atomic<int> g_touchYScalePermille{525};
// The calibration trace (the touch block's [touchtrace] lines): while on, the block
// logs each touch-down, every 30th drag sample and the release, so a calibration pass
// reads the finger fraction and the pre/post-scale positions straight from the log.
// Set through spm_touch_trace_set (the "touchtrace" dk_diag switch, live-flippable).
std::atomic<bool> g_touchTrace{false};


std::mutex g_mutex;
std::array<PADStatus, PAD_MAX_CONTROLLERS> g_pads{};
uint64_t g_padsReadNs = 0;
bool g_keyboardOnAPort = false;
std::array<Motion, PAD_MAX_CONTROLLERS> g_motion{};
std::array<bool, PAD_MAX_CONTROLLERS> g_announced{};

void RefreshPadsLocked() {
    const uint64_t now = SDL_GetTicksNS();
    if (g_padsReadNs != 0 && now - g_padsReadNs < kPadRefreshNs) {
        return;
    }
    g_padsReadNs = now;
    PADRead(g_pads.data());
    InputBindings::Apply(g_pads.data());
    g_keyboardOnAPort = false;
    for (uint32_t port = 0; port < PAD_MAX_CONTROLLERS; ++port) {
        uint32_t count = 0;
        if (PADGetKeyButtonBindings(port, &count) != nullptr) {
            g_keyboardOnAPort = true;
        }
    }
}

// The built-in layout for port 1, used while no port has aurora's keyboard switched on.
Intent KeyboardIntent() {
    Intent intent;
    if (SDL_GetKeyboardFocus() == nullptr) {
        return intent;
    }
    // The keys come from the game's Keybinds tab (Config.toml [keyboard]); none count while one
    // is being picked there, or until the key picked is let go.
    if (Keybinds::Suppressed()) {
        return intent;
    }
    using namespace Keybinds;
    if (Held(kLeft)) intent.buttons |= kScreenLeft;
    if (Held(kRight)) intent.buttons |= kScreenRight;
    if (Held(kUp)) intent.buttons |= kScreenUp;
    if (Held(kDown)) intent.buttons |= kScreenDown;
    if (Held(kJump)) intent.buttons |= kWpadTwo;
    if (Held(kRun)) intent.buttons |= kWpadOne;
    if (Held(Keybinds::kA)) intent.buttons |= kWpadA;
    if (Held(kPlus)) intent.buttons |= kWpadPlus;
    if (Held(kMinus)) intent.buttons |= kWpadMinus;
    intent.shake = Held(kShake);
    intent.tilt = (Held(kTiltRight) ? 1.0f : 0.0f) - (Held(kTiltLeft) ? 1.0f : 0.0f);
    return intent;
}

// Gamepads. Super Paper Mario is single-player, so every connected gamepad (not a real Wii Remote, which
// reaches the game through KPAD) drives player 1 alongside the keyboard; there is no port to pick.
// The pad's type (SDL_GetGamepadType) picks the default layout; Config.toml [gamepad] <type>_<action>
// (xbox_jump = "a,b", types xbox / playstation / nintendo, actions in Keybinds order) replaces one
// action's default with SDL gamepad names: buttons by position (a = bottom, b = right, x = left, y = top,
// back, start, leftshoulder, dpup, touchpad ...) and axes with a direction (rightx-) or none for a
// trigger (lefttrigger). The left stick always moves the remote's D-pad on top of that. The launcher
// writes these; the table is parsed at the first read and re-parsed whenever
// ReloadPadLayouts swaps a fresh table in after an in-game edit.
struct PadInput {
    bool axis = false;
    int id = 0;
    int sign = 0;  // stick direction for an axis, 0 for a trigger
};
using PadLayout = std::array<std::vector<PadInput>, Keybinds::kActionCount>;
enum PadStyle { kXbox, kPlayStation, kNintendo, kPadStyleCount };

// Defaults per style, in Keybinds order: the same jobs the GameCube-pad route gave each position
// (bottom = 2/jump, left and right = 1, top = A, start = +, back/LB/LT = -, RB/RT = shake, right
// stick = tilt). Nintendo pads jump with both B and A (bottom and right), like Mario games there.
// Nintendo exception (Brandon's call, Nov 1, after hands-on with the positional layout): its A and
// 1 defaults are swapped (left = A, top = 1), keeping the feel of the port's first release, whose
// letter-based shim had put A on the left button and 1 on the top one and which he had learned.
constexpr const char* kPadStyleNames[kPadStyleCount] = {"xbox", "playstation", "nintendo"};
constexpr const char* kPadDefaults[Keybinds::kActionCount][kPadStyleCount] = {
    {"lefty-,dpup", "lefty-,dpup", "lefty-,dpup"},
    {"lefty+,dpdown", "lefty+,dpdown", "lefty+,dpdown"},
    {"leftx-,dpleft", "leftx-,dpleft", "leftx-,dpleft"},
    {"leftx+,dpright", "leftx+,dpright", "leftx+,dpright"},
    {"a", "a", "a,b"},
    {"b,x", "b,x", "y"},
    {"y", "y", "x"},
    {"rightshoulder,righttrigger", "rightshoulder,righttrigger", "rightshoulder,righttrigger"},
    {"", "", ""},  // tilt: SPM gameplay never reads it; the right stick aims the pointer instead
    {"", "", ""},
    {"start", "start", "start"},
    {"back,leftshoulder,lefttrigger", "back,touchpad,leftshoulder,lefttrigger", "back,leftshoulder,lefttrigger"},
};
constexpr const char* kPadActionKeys[Keybinds::kActionCount] = {
    "up", "down", "left", "right", "jump", "run", "a", "shake", "tilt_left", "tilt_right", "plus", "minus",
};

std::vector<PadInput> ParsePadInputs(const std::string& text) {
    std::vector<PadInput> inputs;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t comma = text.find(',', start);
        std::string name = RuntimeConfigFile::Trim(
            std::string_view(text).substr(start, comma == std::string::npos ? std::string::npos : comma - start));
        PadInput input;
        if (!name.empty() && (name.back() == '+' || name.back() == '-')) {
            input.sign = name.back() == '+' ? 1 : -1;
            name.pop_back();
        }
        if (name == kPadUnboundValue) {
            // "none": the stored word for an action the player cleared on
            // purpose (virtual_remote.h). Not an input; skip it quietly
            // rather than logging it as an unknown name below.
        } else if (const SDL_GamepadAxis axis = SDL_GetGamepadAxisFromString(name.c_str()); axis != SDL_GAMEPAD_AXIS_INVALID) {
            input.axis = true;
            input.id = axis;
            inputs.push_back(input);
        } else if (const SDL_GamepadButton button = SDL_GetGamepadButtonFromString(name.c_str());
                   button != SDL_GAMEPAD_BUTTON_INVALID) {
            input.id = button;
            inputs.push_back(input);
        } else if (!name.empty()) {
            RT_LOGF(RT_TAG_CONFIG, "[gamepad] unknown input '%s'\n", name.c_str());
        }
        if (comma == std::string::npos) {
            break;
        }
        start = comma + 1;
    }
    return inputs;
}

#if defined(__SWITCH__)
static_assert(Keybinds::kActionCount == 12, "the pad binding migration's tables are sized for 12 actions");
// The one-time [gamepad] migration (pad_binding_migration.h): bindings a pre-fix Switch
// build captured name the letters the player pressed, and this build reads names as
// positions. Runs before the first layout is built from the file; the decision logic and
// the rotation live in the header, this is only the file handling around them. The
// original file is copied to Config.toml.pre-pad-migration.bak first (an existing backup
// is never overwritten: it is the pristine copy) and whatever happened is logged.
void MigratePreFixPadBindings() {
    const auto path = RuntimeConfigFile::ResolveConfigPath();
    std::vector<std::string> lines;
    {
        // Scoped reader, closed before the write below opens the file: the Switch
        // filesystem refuses a write open of a file still open for reading (the same
        // trap RuntimeConfigFile::WriteSetting documents).
        std::ifstream input(path);
        if (!input) {
            return;
        }
        std::string line;
        while (std::getline(input, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            lines.push_back(std::move(line));
        }
    }

    const RuntimeUserConfig& config = RuntimeConfigFile::Get();
    PadBindingMigration::Facts facts;
    facts.switchSeed = config.resolutionMultiplier && *config.resolutionMultiplier == 1.5f &&
                       config.frameInterpolationFps && *config.frameInterpolationFps == 0 &&
                       config.aspectMode && *config.aspectMode == 1;
    facts.pcEvidence = config.windowPosX || config.windowPosY || config.windowWidth ||
                       config.windowHeight ||
                       (config.graphicsApi && *config.graphicsApi != "auto") ||
                       (config.dvdRoot && PadBindingMigration::LooksLikeWindowsPath(*config.dvdRoot));

    std::array<std::string_view, 12> actionKeys{};
    std::array<std::string_view, 12> nintendoDefaults{};
    for (size_t i = 0; i < actionKeys.size(); ++i) {
        actionKeys[i] = kPadActionKeys[i];
        nintendoDefaults[i] = kPadDefaults[i][kNintendo];
    }
    const PadBindingMigration::Result result =
        PadBindingMigration::MigrateGamepadLines(lines, actionKeys, nintendoDefaults, facts);
    using Outcome = PadBindingMigration::Outcome;
    if (result.outcome == Outcome::kNoBindings || result.outcome == Outcome::kAlreadyStamped ||
        !result.changed) {
        return;
    }

    std::error_code ec;
    const auto backup = path.parent_path() /
                        (RuntimeConfigFile::PathToUtf8(path.filename()) + ".pre-pad-migration.bak");
    if (!std::filesystem::exists(backup, ec)) {
        std::filesystem::copy_file(path, backup, ec);
        if (ec) {
            RT_LOGF(RT_TAG_CONFIG,
                    "[gamepad] pad binding migration: could not back up Config.toml (%s); file left untouched\n",
                    ec.message().c_str());
            return;
        }
    }

    bool wrote = false;
    {
        std::ofstream output(path, std::ios::trunc);
        if (output) {
            for (const auto& outputLine : lines) {
                output << outputLine << '\n';
            }
            wrote = static_cast<bool>(output);
        }
    }
    if (!wrote) {
        // The C stdio fallback, for the same reason WriteSetting has one.
        FILE* file = std::fopen(RuntimeConfigFile::PathToUtf8(path).c_str(), "w");
        if (file == nullptr) {
            RT_LOGF(RT_TAG_CONFIG, "[gamepad] pad binding migration: could not rewrite Config.toml; file left as the backup\n");
            return;
        }
        wrote = true;
        for (const auto& outputLine : lines) {
            wrote = wrote && std::fputs(outputLine.c_str(), file) >= 0 && std::fputc('\n', file) != EOF;
        }
        wrote = wrote && std::fclose(file) == 0;
        if (!wrote) {
            RT_LOGF(RT_TAG_CONFIG, "[gamepad] pad binding migration: could not rewrite Config.toml; file left as the backup\n");
            return;
        }
    }

    // The config was parsed before the file changed; bring the in-memory copy along so
    // this run uses the rotated bindings too.
    for (const auto& [key, value] : result.rotatedValues) {
        RuntimeConfigFile::Mutable().gamepadBindings[key] = value;
    }
    switch (result.outcome) {
    case Outcome::kRotated:
        RT_LOGF(RT_TAG_CONFIG,
                "[gamepad] pad bindings were saved by a pre-fix Switch build: rotated %d binding(s) "
                "into the positional frame; the original is Config.toml.pre-pad-migration.bak\n",
                result.rotatedBindings);
        break;
    case Outcome::kKeptDefaults:
        RT_LOGF(RT_TAG_CONFIG,
                "[gamepad] pad bindings already match the current defaults; marked as positional, nothing rotated\n");
        break;
    case Outcome::kKeptNoProvenance:
        RT_LOGF(RT_TAG_CONFIG,
                "[gamepad] pad bindings present, but this Config.toml does not look Switch-written; "
                "left untouched and marked so the question is not asked again\n");
        break;
    default:
        break;
    }
}
#endif

std::array<PadLayout, kPadStyleCount> BuildPadLayouts() {
#if defined(__SWITCH__)
    static std::once_flag padMigrationOnce;
    std::call_once(padMigrationOnce, MigratePreFixPadBindings);
#endif
    std::array<PadLayout, kPadStyleCount> result;
    for (int style = 0; style < kPadStyleCount; ++style) {
        for (int action = 0; action < Keybinds::kActionCount; ++action) {
            const std::string custom =
                RuntimeConfigFile::GamepadBinding(std::string(kPadStyleNames[style]) + "_" + kPadActionKeys[action]);
            // A stored "none" is a deliberate unbind, not an absent key: it
            // parses to no inputs instead of falling back to the defaults.
            result[style][action] = ParsePadInputs(
                custom == kPadUnboundValue ? "" : (custom.empty() ? kPadDefaults[action][style] : custom));
        }
    }
    return result;
}

// The live layouts, behind a shared pointer so a reload never mutates a
// table a frame is reading: a built table is immutable, GamepadIntent holds
// one snapshot for its whole read, and a reload publishes a whole new table
// by swapping the pointer under the mutex (held only for the copy). The old
// table is freed when the last reader's snapshot goes away.
std::mutex g_layoutsMutex;
std::shared_ptr<const std::array<PadLayout, kPadStyleCount>> g_layouts;

std::shared_ptr<const std::array<PadLayout, kPadStyleCount>> CurrentPadLayouts() {
    std::lock_guard<std::mutex> lock(g_layoutsMutex);
    if (g_layouts == nullptr) {
        g_layouts = std::make_shared<const std::array<PadLayout, kPadStyleCount>>(BuildPadLayouts());
    }
    return g_layouts;
}

PadStyle StyleFor(SDL_Gamepad* gamepad) {
    switch (SDL_GetGamepadType(gamepad)) {
    case SDL_GAMEPAD_TYPE_PS3:
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5:
        return kPlayStation;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
        return kNintendo;
    default:
        return kXbox;
    }
}

bool PadInputHeld(SDL_Gamepad* gamepad, const PadInput& input) {
    if (!input.axis) {
        return SDL_GetGamepadButton(gamepad, static_cast<SDL_GamepadButton>(input.id));
    }
    const float value = SDL_GetGamepadAxis(gamepad, static_cast<SDL_GamepadAxis>(input.id)) / 32767.0f;
    return (input.sign == 0 ? value : value * static_cast<float>(input.sign)) > 0.5f;
}

Intent GamepadIntent() {
    Intent intent;
    const auto layouts = CurrentPadLayouts();  // one snapshot for the whole read; bad entries logged as it was built
    // On-screen button prompts follow the pad last pressed (else the first one); none = the game's Wii Remote icons.
    static int s_lastPressedStyle = -1;
    int firstStyle = -1;
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    for (int i = 0; ids != nullptr && i < count; ++i) {
        SDL_Gamepad* gamepad = SDL_GetGamepadFromID(ids[i]);
        if (gamepad == nullptr) gamepad = SDL_OpenGamepad(ids[i]);  // not opened by Aurora's GAMEPAD_ADDED handler (yet)
        if (gamepad == nullptr) {
            static SDL_JoystickID s_failed = 0;
            if (s_failed != ids[i]) { s_failed = ids[i]; RT_LOGF(RT_TAG_CONFIG, "[gamepad] cannot open pad %u: %s\n", unsigned(ids[i]), SDL_GetError()); }
            continue;
        }
        {  // once per pad: what was found, and its first input (diagnoses "controller does nothing")
            static std::vector<std::pair<SDL_JoystickID, bool>> s_seen;
            auto it = std::find_if(s_seen.begin(), s_seen.end(), [&](const auto& e) { return e.first == ids[i]; });
            if (it == s_seen.end()) {
                RT_LOGF(RT_TAG_CONFIG, "[gamepad] using '%s' (type %d) for player 1\n", SDL_GetGamepadName(gamepad), int(SDL_GetGamepadType(gamepad)));
                s_seen.emplace_back(ids[i], false);
                it = s_seen.end() - 1;
            }
            if (!it->second && (SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_SOUTH) || SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_EAST) ||
                                std::fabs(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f) > 0.5f)) {
                it->second = true;
                RT_LOGF(RT_TAG_CONFIG, "[gamepad] first input from '%s'\n", SDL_GetGamepadName(gamepad));
            }
        }
        const WiiRemoteInput::Kind kind = WiiRemoteInput::KindForName(SDL_GetGamepadName(gamepad));
        if (kind != WiiRemoteInput::Kind::NotWii && kind != WiiRemoteInput::Kind::WiiUPro) {
            continue;  // a real Wii Remote: the game reads it through KPAD
        }
        // Real motion, when this pad has an accelerometer: enable it and take the
        // freshest sample. SDL reports proper acceleration in m/s^2 (x right,
        // y top, z toward the player); the remote's frame wants the gravity
        // direction in g, with z along the long axis toward the buttons end, so
        // each axis is negated and the player's toward/away axis becomes x.
        if (!intent.hasImu && SDL_GamepadHasSensor(gamepad, SDL_SENSOR_ACCEL)) {
            SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_ACCEL, true);
            float data[3];
            if (SDL_GetGamepadSensorData(gamepad, SDL_SENSOR_ACCEL, data, 3)) {
                constexpr float kGravityMs2 = 9.80665f;  // SDL_STANDARD_GRAVITY
                intent.hasImu = true;
                intent.imu[0] = -data[2] / kGravityMs2;
                intent.imu[1] = -data[1] / kGravityMs2;
                intent.imu[2] = -data[0] / kGravityMs2;
                static bool s_imuLogged = false;
                if (!s_imuLogged) {
                    s_imuLogged = true;
                    RT_LOGF(RT_TAG_CONFIG,
                            "[motion] IMU live on '%s': sdl accel %.2f %.2f %.2f m/s^2, remote %.2f %.2f %.2f g "
                            "(rest, held normally, should read near 0 -1 0)\n",
                            SDL_GetGamepadName(gamepad), data[0], data[1], data[2], intent.imu[0], intent.imu[1],
                            intent.imu[2]);
                }
            }
        }
        const PadStyle style = StyleFor(gamepad);
        const PadLayout& layout = (*layouts)[style];
        if (firstStyle < 0) firstStyle = style;
        const Intent before = intent;
        const auto held = [&](int action) {
            for (const PadInput& input : layout[action]) {
                if (PadInputHeld(gamepad, input)) return true;
            }
            return false;
        };
        using namespace Keybinds;
        if (held(kLeft)) intent.buttons |= kScreenLeft;
        if (held(kRight)) intent.buttons |= kScreenRight;
        if (held(kUp)) intent.buttons |= kScreenUp;
        if (held(kDown)) intent.buttons |= kScreenDown;
        // The left stick is the remote's D-pad, in eight directions (same sectors as the pad route).
        const float sx = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
        const float sy = -SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;  // +y up
        constexpr float kStickMin = kStickThreshold / 127.0f;
        if (sx * sx + sy * sy >= kStickMin * kStickMin) {
            if (std::fabs(sx) >= kDiagonalSlope * std::fabs(sy)) intent.buttons |= sx < 0 ? kScreenLeft : kScreenRight;
            if (std::fabs(sy) >= kDiagonalSlope * std::fabs(sx)) intent.buttons |= sy < 0 ? kScreenDown : kScreenUp;
        }
        if (held(kJump)) intent.buttons |= kWpadTwo;
        if (held(kRun)) intent.buttons |= kWpadOne;
        if (held(Keybinds::kA)) intent.buttons |= kWpadA;
        if (held(kPlus)) intent.buttons |= kWpadPlus;
        if (held(kMinus)) intent.buttons |= kWpadMinus;
        intent.shake = intent.shake || held(kShake);
        const float tilt = (held(kTiltRight) ? 1.0f : 0.0f) - (held(kTiltLeft) ? 1.0f : 0.0f);
        if (tilt != 0.0f) intent.tilt = tilt;
        // Tilt Island and the other arcade games steer by tilting the remote: there the left stick tilts it too.
        else if (std::fabs(sx) >= kTiltDeadZone && InArcade()) intent.tilt = std::clamp(sx, -1.0f, 1.0f);
        if (intent.buttons != before.buttons || intent.shake != before.shake) s_lastPressedStyle = style;
    }
    SDL_free(ids);
    if (firstStyle < 0) s_lastPressedStyle = -1;
    const int appliedStyle = s_lastPressedStyle >= 0 ? s_lastPressedStyle : firstStyle;
    // The prompt letters follow the same bindings the prompts' actions answer to: feed the
    // texture compositor the primary input of every action for the style in use, taken from
    // the layouts this read is built from (themselves parsed from the Config.toml [gamepad]
    // values the Controls panel resolves at draw time, so the two can never disagree).
    // SDL's own string tables name the inputs, in the grammar the config stores.
    if (appliedStyle >= 0) {
        const PadLayout& layout = (*layouts)[appliedStyle];
        std::array<std::string, Keybinds::kActionCount> owned;
        std::array<const char*, Keybinds::kActionCount> names{};
        for (int action = 0; action < Keybinds::kActionCount; ++action) {
            if (layout[action].empty()) {
                continue;
            }
            const PadInput& input = layout[action].front();
            if (input.axis) {
                const char* base = SDL_GetGamepadStringForAxis(static_cast<SDL_GamepadAxis>(input.id));
                if (base == nullptr) {
                    continue;
                }
                owned[action] = base;
                if (input.sign != 0) {
                    owned[action] += input.sign < 0 ? '-' : '+';
                }
                names[action] = owned[action].c_str();
            } else {
                names[action] = SDL_GetGamepadStringForButton(static_cast<SDL_GamepadButton>(input.id));
            }
        }
        aurora_set_gamepad_bindings(appliedStyle, names.data(), static_cast<int>(names.size()));
    }
    aurora_set_button_icon_style(appliedStyle);
    return intent;
}

// The on-screen remote and phone motion set through SetTouchState.
Intent TouchIntent() {
    Intent intent;
    const uint32_t touch = g_touchButtons.load(std::memory_order_relaxed) |
                           g_touchButtonsSinceRead.exchange(0, std::memory_order_relaxed);
    if (touch & kTouchLeft) intent.buttons |= kScreenLeft;
    if (touch & kTouchRight) intent.buttons |= kScreenRight;
    if (touch & kTouchUp) intent.buttons |= kScreenUp;
    if (touch & kTouchDown) intent.buttons |= kScreenDown;
    if (touch & kTouchOne) intent.buttons |= kWpadOne;
    if (touch & kTouchTwo) intent.buttons |= kWpadTwo;
    if (touch & kTouchA) intent.buttons |= kWpadA;
    if (touch & kTouchPlus) intent.buttons |= kWpadPlus;
    if (touch & kTouchMinus) intent.buttons |= kWpadMinus;
    intent.shake = g_touchShake.load(std::memory_order_relaxed) ||
                   g_touchShakeSinceRead.exchange(false, std::memory_order_relaxed);
    intent.tilt = std::clamp(g_touchTilt.load(std::memory_order_relaxed), -1.0f, 1.0f);
    return intent;
}

// A GameCube-style pad state (after the user's remapping) as the sideways remote.
Intent PadIntent(const PADStatus& pad) {
    Intent intent;
    const uint32_t b = pad.button;
    if (b & PAD_BUTTON_LEFT) intent.buttons |= kScreenLeft;
    if (b & PAD_BUTTON_RIGHT) intent.buttons |= kScreenRight;
    if (b & PAD_BUTTON_UP) intent.buttons |= kScreenUp;
    if (b & PAD_BUTTON_DOWN) intent.buttons |= kScreenDown;
    const int sx = pad.stickX;
    const int sy = pad.stickY;  // +y up
    if (sx * sx + sy * sy >= kStickThreshold * kStickThreshold) {
        if (std::abs(sx) >= kDiagonalSlope * std::abs(sy)) intent.buttons |= sx < 0 ? kScreenLeft : kScreenRight;
        if (std::abs(sy) >= kDiagonalSlope * std::abs(sx)) intent.buttons |= sy < 0 ? kScreenDown : kScreenUp;
    }
    if (b & PAD_BUTTON_A) intent.buttons |= kWpadTwo;
    if (b & (PAD_BUTTON_B | PAD_BUTTON_X)) intent.buttons |= kWpadOne;
    if (b & PAD_BUTTON_Y) intent.buttons |= kWpadA;
    if (b & PAD_BUTTON_START) intent.buttons |= kWpadPlus;
    if ((pad.extButton & PAD_BUTTON_BACK) != 0 || (b & PAD_TRIGGER_L) != 0 || pad.triggerLeft >= kTriggerThreshold) {
        intent.buttons |= kWpadMinus;
    }
    intent.shake = (b & (PAD_TRIGGER_Z | PAD_TRIGGER_R)) != 0 || pad.triggerRight >= kTriggerThreshold;
    const float x = static_cast<float>(pad.substickX) / 127.0f;
    intent.tilt = std::fabs(x) < kTiltDeadZone ? 0.0f : std::clamp(x, -1.0f, 1.0f);
    return intent;
}

// Accelerometer for the requested motion, in KPAD's frame (rest: y = -1). Tilting clockwise lowers
// the right end and raises the left one, where the remote's pointer end is, so gravity shows up on
// the remote's long axis (KPAD z) as +sin(angle).
void ApplyMotion(Motion& motion, const Intent& intent, WiiRemoteInput::KpadSample& sample) {
    if (intent.shake && motion.shakeFrame >= kShakeFrames) {
        motion.shakeFrame = 0;
    }
    motion.tilt += (intent.tilt - motion.tilt) * kTiltFollow;
    if (std::fabs(motion.tilt) < 0.001f) {
        motion.tilt = 0.0f;
    }
    // A live accelerometer wins over everything synthesized: the player's own
    // shaking, tilting and gravity, straight into the sample. A sample that is
    // not finite or beyond the sensor's +-8 g range is a glitch; that frame
    // falls through to the synthesized path below instead. The one exception is
    // an explicit shake input (R/ZR held, or the touch shake): while its flick
    // is running the flick wins, so the button hold keeps working on pads that
    // also have a live sensor.
    if (intent.hasImu && motion.shakeFrame >= kShakeFrames) {
        const float x = intent.imu[0], y = intent.imu[1], z = intent.imu[2];
        const float mag2 = x * x + y * y + z * z;
        if (std::isfinite(mag2) && mag2 <= 64.0f) {
            sample.acc[0] = x;
            sample.acc[1] = y;
            sample.acc[2] = z;
            motion.shakeFrame = kShakeFrames;  // keep the flick parked while the IMU drives
            return;
        }
    }
    const float angle = motion.tilt * kMaxTiltRadians;
    sample.acc[0] = 0.0f;
    sample.acc[1] = -std::cos(angle);
    sample.acc[2] = std::sin(angle);
    if (motion.shakeFrame < kShakeFrames) {
        sample.acc[1] += kShakeFlickG[motion.shakeFrame++];
    }
}

void AnnounceLocked(uint32_t chan, bool pad) {
    if (g_announced[chan]) {
        return;
    }
    g_announced[chan] = true;
    const char* source = "keyboard and every connected gamepad";
    if (pad) {
        const s32 index = PADGetIndexForPort(chan);
        SDL_Gamepad* gamepad = index >= 0 ? PADGetSDLGamepadForIndex(static_cast<u32>(index)) : nullptr;
        const char* name = gamepad != nullptr ? SDL_GetGamepadName(gamepad) : nullptr;
        source = name != nullptr ? name : g_keyboardOnAPort ? "keyboard (settings bindings)" : "controller";
    }
    RT_LOGF(RT_TAG_RUNTIME, "player %u: %s as a sideways Wii Remote\n", chan + 1, source);
}

} // namespace

// The Touch Tippi calibration's frontend handshakes (device.cpp, declared there the
// same way as the other runtime handshakes): diag_init hands the dk_diag.txt values
// over at boot, on top of the compiled-in candidate defaults in the atomics above.
// The scales are per-mille integers because the dk_diag plumbing is bool-only; the
// trace is a plain bool, and diag_set forwards flips to it live.
extern "C" void spm_touch_xscale_set(int permille) { g_touchXScalePermille.store(permille, std::memory_order_relaxed); }
extern "C" void spm_touch_yscale_set(int permille) { g_touchYScalePermille.store(permille, std::memory_order_relaxed); }
extern "C" void spm_touch_trace_set(bool enabled) { g_touchTrace.store(enabled, std::memory_order_relaxed); }

// In one of SPM's arcade minigames (maps mg*: Forget Me Not, Mansion Patrol, Tilt Island ...)? The map name sits at
// +0x44 of the spmario globals (gp).
bool InArcade() {
    uint32_t gp = 0;
    return Memory::TryRead32(0x8056D198u, gp) && Memory::Contains(gp, 0x48) && Memory::Read8(gp + 0x44) == 'm' &&
           Memory::Read8(gp + 0x45) == 'g';
}

void SetTouchState(uint32_t touchButtons, bool shake, float tilt) {
    g_touchButtons.store(touchButtons, std::memory_order_relaxed);
    g_touchButtonsSinceRead.fetch_or(touchButtons, std::memory_order_relaxed);
    g_touchShake.store(shake, std::memory_order_relaxed);
    if (shake) {
        g_touchShakeSinceRead.store(true, std::memory_order_relaxed);
    }
    g_touchTilt.store(std::isfinite(tilt) ? tilt : 0.0f, std::memory_order_relaxed);
}

bool Present(uint32_t chan) {
    if (chan >= PAD_MAX_CONTROLLERS) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    RefreshPadsLocked();
    return chan == 0 || g_pads[chan].err == PAD_ERR_NONE;
}

// The Wii Remote's IR pointer. SPM reads KPAD pos / dpd_valid_fg straight from wpadmgr for Tippi's pointer, item
// aiming and the HOME menu; a sideways remote is "pointing at the screen" only while the player aims it. Here the
// right stick (any gamepad) or mouse movement over the window aims it, and it stays on screen for a moment after.
// Never keep it up from the game's wpadmgr cursor flag (flags bit 2): seq_gameInit sets that for all gameplay, and a
// pointer that is always on screen freezes Mario (he runs in place).
// Which device player 1 last pressed something on. While it's a gamepad the mouse never aims the pointer: a nudged
// mouse (or one moved to start a screen recording) would bring Tippi's pointer up and freeze Mario mid-run.
bool g_lastInputWasPad = false;

// One [touchlog] line (see g_touchLog above). The game's copy trails the fed position by
// one sample, because the game derives it after this read hands the sample over; the fit
// script pairs each fed value with the game's later copy of it rather than trusting the
// lines to line up. Offsets are spm-decomp's (WpadWork: pointingPos[0] at 0x4C, statuses
// at 0x6C; KPADStatus: pos at 0x20, dpd status at 0x5E), and the wpadmgr pointer is the
// same r13-relative read the map sweep's SPM_SWEEP_WPAD line uses (USA rev 0 only).
void LogTouchSample(const char* phase, float fingerX, float fingerY, uint32_t surfaceW, uint32_t surfaceH,
                    const float pos[2]) {
    static uint32_t sequence = 0;
    constexpr uint32_t kWpadWorkPtr = 0x80574F20u - 0x7D68u;
    const auto settings = DisplaySettings::Current();
    char game[160] = "game n/a";
    uint32_t wp = 0;
    if (Memory::TryRead32(kWpadWorkPtr, wp) && Memory::Contains(wp, 0x9DC8)) {
        const uint32_t status = wp + 0x6C;
        std::snprintf(game, sizeof game, "game kpad %.4f,%.4f dpd %d pointing %.3f,%.3f cursor %d",
                      Memory::ReadFloat32(status + 0x20), Memory::ReadFloat32(status + 0x24),
                      static_cast<int>(static_cast<int8_t>(Memory::Read8(status + 0x5E))),
                      Memory::ReadFloat32(wp + 0x4C), Memory::ReadFloat32(wp + 0x50),
                      (Memory::Read32(wp) & 2u) ? 1 : 0);
    }
    RT_LOGF(RT_TAG_RUNTIME,
            "[touchlog] %u %s aspect %d wide %d surface %ux%u finger %.1f,%.1f fed %.4f,%.4f %s\n", sequence++,
            phase, static_cast<int>(settings.aspect), DisplaySettings::GameWidescreen() ? 1 : 0, surfaceW,
            surfaceH, fingerX * static_cast<float>(surfaceW), fingerY * static_cast<float>(surfaceH), pos[0],
            pos[1], game);
}

void UpdatePointer(WiiRemoteInput::KpadSample& sample) {
    static float pos[2] = {0.0f, 0.0f};
    static uint64_t lastNs = 0, visibleUntilNs = 0;
    static float lastMouse[2] = {-1.0f, -1.0f};
    static bool mouseAiming = false;
    constexpr uint64_t kLingerNs = 2'000'000'000ull;  // pointer stays up this long after the last aim input
    constexpr float kStickSpeed = 1.6f;                // half-screens per second at full right-stick deflection
    constexpr float kStickDeadZone = 0.25f;

    const uint64_t now = SDL_GetTicksNS();
    const float dt = lastNs ? std::min(0.1f, static_cast<float>(now - lastNs) / 1e9f) : 0.0f;
    lastNs = now;
    // An L3/R3 radial owns the sticks while it is up (settings_overlay.cpp):
    // the pointer neither moves nor lingers behind it, and the stick that
    // aimed the ring must centre once before it can summon Tippi again.
    // Radial-only; every other menu keeps the pointer behaviour it had.
    static SpmRadial::PointerGuard radialPointer;
    if (settings_overlay::RadialMenuOpen()) {
        radialPointer.StickMayAim(true, false);
        visibleUntilNs = 0;
        mouseAiming = false;
        return;
    }
    // Arcade minigames aim with the pointer the whole time: once the stick has brought it up it stays, where it was,
    // instead of hiding after kLingerNs (issue #35).
    if (InArcade() && visibleUntilNs != 0) visibleUntilNs = now + kLingerNs;
    const bool wasVisible = now < visibleUntilNs;
    const auto aim = [&](bool fromMouse) {
        if (!wasVisible && !fromMouse) pos[0] = pos[1] = 0.0f;  // the stick brings it up in the middle
        visibleUntilNs = now + kLingerNs;
        mouseAiming = fromMouse;
    };

    // Right stick of every gamepad (velocity).
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    const auto rightStick = [&](int i, float& rx, float& ry) {
        SDL_Gamepad* pad = SDL_GetGamepadFromID(ids[i]);
        if (pad == nullptr) return false;
        rx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX) / 32767.0f;
        ry = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY) / 32767.0f;  // +y down, like KPAD pos
        return rx * rx + ry * ry >= kStickDeadZone * kStickDeadZone;
    };
    bool stickDeflected = false;
    for (int i = 0; ids != nullptr && i < count; ++i) {
        float rx = 0.0f, ry = 0.0f;
        stickDeflected = rightStick(i, rx, ry) || stickDeflected;
    }
    if (radialPointer.StickMayAim(false, stickDeflected)) {
        for (int i = 0; ids != nullptr && i < count; ++i) {
            float rx = 0.0f, ry = 0.0f;
            if (!rightStick(i, rx, ry)) continue;
            aim(false);
            pos[0] += rx * kStickSpeed * dt;
            pos[1] += ry * kStickSpeed * dt;
        }
    }
    SDL_free(ids);

    // Mouse over the game window (absolute): the game's own 16:9 (or 4:3) view inside the presented picture.
    if (SDL_Window* window = RuntimeConfigFile::MousePointer(true) ? SDL_GetMouseFocus() : nullptr) {
        float mx = 0.0f, my = 0.0f;
        const SDL_MouseButtonFlags buttons = SDL_GetMouseState(&mx, &my);
        int w = 0, h = 0;
        if (SDL_GetWindowSize(window, &w, &h) && w > 0 && h > 0) {
            // Aim only on a real movement (several pixels), and only when keyboard/mouse is the device in use.
            const float moved = std::fabs(mx - lastMouse[0]) + std::fabs(my - lastMouse[1]);
            if (lastMouse[0] < 0.0f || g_lastInputWasPad) {
                lastMouse[0] = mx;
                lastMouse[1] = my;
                if (g_lastInputWasPad && mouseAiming) {  // gamepad took over: drop the mouse's pointer now
                    mouseAiming = false;
                    visibleUntilNs = 0;
                }
            } else if (moved >= 6.0f) {
                aim(true);
                lastMouse[0] = mx;
                lastMouse[1] = my;
            }
            if (mouseAiming && now < visibleUntilNs) {
                const auto settings = DisplaySettings::Current();
                const float windowAspect = static_cast<float>(w) / static_cast<float>(h);
                const float pictureAspect = settings.aspect == DisplaySettings::kAspect4x3    ? 4.0f / 3.0f
                                            : settings.aspect == DisplaySettings::kAspect16x9  ? 16.0f / 9.0f
                                            : settings.aspect == DisplaySettings::kAspectCinematic
                                                ? DisplaySettings::kRatioCinematic
                                                : windowAspect;
                const float pictureH = pictureAspect >= windowAspect ? static_cast<float>(w) / pictureAspect
                                                                     : static_cast<float>(h);
                const float pictureW = pictureH * pictureAspect;
                const float viewW = std::min(pictureW, pictureH * (DisplaySettings::GameWidescreen() ? 16.0f / 9.0f : 4.0f / 3.0f));
                pos[0] = (mx - w * 0.5f) / (viewW * 0.5f);
                pos[1] = (my - h * 0.5f) / (pictureH * 0.5f);
                if (buttons & SDL_BUTTON_LMASK) sample.hold |= kWpadA;  // click = A where you point
            }
        }
    }


    // Touchscreen (absolute, like the mouse; on the Switch, the handheld panel): a drag
    // aims Tippi's pointer and nothing else — no A while the finger is down, where copying
    // the mouse's held click would fire the moment a drag crossed a target. Letting go
    // latches the position, keeps the pointer up for the usual linger and pulses A for a
    // few frames: the port cannot know whether the release point is on an interactable,
    // so the pulse is unconditional and the game decides hit or miss, exactly like a
    // missed mouse click. In the arcade pointer games aiming is continuous and select is
    // deliberate, so a release there owes no pulse (InArcade). Off unless the player turns
    // it on ([input] touch_tippi); with it off this block is skipped whole, and with no
    // finger down it changes nothing.
    static bool touchDown = false;
    static SDL_FingerID touchFinger = 0;
    static int touchPulseFrames = 0;
    static int touchSampleCount = 0;  // drag samples since touch-down, for the trace's every-30th line
    static float touchLastFrac[2] = {0.0f, 0.0f};   // the last drag sample's numbers, kept while the
    static float touchLastPre[2] = {0.0f, 0.0f};    // trace is off too (three float pairs per sample),
    static float touchLastPost[2] = {0.0f, 0.0f};   // so the release line is exact when the trace is on
    constexpr int kTouchPulseFrames = 3;  // ~50 ms at the game's read rate: a short tap of A
    if (RuntimeConfigFile::TouchTippi(false)) {
        bool fingerDown = false;
        float fingerX = 0.0f, fingerY = 0.0f;
        int deviceCount = 0;
        SDL_TouchID* devices = SDL_GetTouchDevices(&deviceCount);
        for (int d = 0; devices != nullptr && d < deviceCount && !fingerDown; ++d) {
            int fingerCount = 0;
            SDL_Finger** fingers = SDL_GetTouchFingers(devices[d], &fingerCount);
            for (int f = 0; fingers != nullptr && f < fingerCount; ++f) {
                if (fingers[f] == nullptr) continue;
                // One finger steers: the first one down. A second finger neither steals
                // the drag nor ends it; it is ignored until the first one lifts.
                if (touchDown && fingers[f]->id != touchFinger) continue;
                fingerDown = true;
                touchFinger = fingers[f]->id;
                fingerX = fingers[f]->x;
                fingerY = fingers[f]->y;
                break;
            }
            SDL_free(fingers);
        }
        SDL_free(devices);
        if (fingerDown) {
            uint32_t surfaceW = 0, surfaceH = 0;
            AuroraGetSurfaceSize(&surfaceW, &surfaceH);
            if (surfaceW > 0 && surfaceH > 0) {
                // The mouse's letterbox arithmetic, fed the finger's position in surface
                // pixels: finger coordinates are normalised over the presented surface,
                // the mouse's are pixels in the window presenting it, and the surface
                // Aurora reports is that window's own size, so the two feeds agree.
                // aim(true) for the absolute source's no-centre-reset; the mouse is then
                // stood down as the aiming source, or its stale position would take the
                // pointer back on the release frame and spoil the latch.
                aim(true);
                mouseAiming = false;
                const auto settings = DisplaySettings::Current();
                const float windowAspect = static_cast<float>(surfaceW) / static_cast<float>(surfaceH);
                const float pictureAspect = settings.aspect == DisplaySettings::kAspect4x3    ? 4.0f / 3.0f
                                            : settings.aspect == DisplaySettings::kAspect16x9  ? 16.0f / 9.0f
                                            : settings.aspect == DisplaySettings::kAspectCinematic
                                                ? DisplaySettings::kRatioCinematic
                                                : windowAspect;
                const float pictureH = pictureAspect >= windowAspect ? static_cast<float>(surfaceW) / pictureAspect
                                                                     : static_cast<float>(surfaceH);
                const float pictureW = pictureH * pictureAspect;
                const float viewW = std::min(pictureW, pictureH * (DisplaySettings::GameWidescreen() ? 16.0f / 9.0f : 4.0f / 3.0f));
                pos[0] = (fingerX * static_cast<float>(surfaceW) - surfaceW * 0.5f) / (viewW * 0.5f);
                pos[1] = (fingerY * static_cast<float>(surfaceH) - surfaceH * 0.5f) / (pictureH * 0.5f);
                // Calibration (hands-on, Nov 10-11, 2026): with the identity feed
                // above, the pointer overshoots the finger by a centre-referenced
                // gain - exact at centre, growing toward the edges - because the
                // gain sits in the game's own pointer conversion, not in this feed
                // (the feed is the mouse's own arithmetic and reduces to the
                // identity map on this panel). The first model blamed the game's
                // 4:3-against-16:9 width duality and pre-divided X by 4/3 in
                // widescreen boots; the Nov 11 measurement session replaced the
                // model with numbers: the guest's gain is about 1.70-1.83 in X
                // and about 1.89 in Y (Y from a single off-centre hold, so its
                // scale stays provisional until a confirmation pass measures
                // it). The feed therefore pre-divides both axes by per-mille
                // scales (g_touchXScalePermille / g_touchYScalePermille, 575 /
                // 525 as compiled in; the "touchxscale" / "touchyscale"
                // dk_diag.txt lines override them per boot) when the game booted
                // widescreen, so the game's conversion lands the pointer on the
                // finger; a 4:3 boot's mapping already agrees with its canvas
                // and is left alone.
                const float preX = pos[0], preY = pos[1];
                const bool wide = DisplaySettings::GameWidescreen();
                const int xScale = g_touchXScalePermille.load(std::memory_order_relaxed);
                const int yScale = g_touchYScalePermille.load(std::memory_order_relaxed);
                if (wide) {
                    pos[0] *= xScale / 1000.0f;
                    pos[1] *= yScale / 1000.0f;
                }
                // The calibration trace (the "touchtrace" switch): log the
                // touch-down, every 30th drag sample and (in the release branch
                // below) the release, with the finger fraction and the positions
                // before and after the scales, so a calibration pass reads its
                // fit straight from the log. The last sample's numbers are kept
                // either way, so the release line is exact.
                touchLastFrac[0] = fingerX;
                touchLastFrac[1] = fingerY;
                touchLastPre[0] = preX;
                touchLastPre[1] = preY;
                touchLastPost[0] = pos[0];
                touchLastPost[1] = pos[1];
                if (g_touchTrace.load(std::memory_order_relaxed) &&
                    (!touchDown || touchSampleCount % 30 == 0)) {
                    RT_LOGF(RT_TAG_RUNTIME,
                            "[touchtrace] %s frac=(%.4f, %.4f) posPre=(%.4f, %.4f) posPost=(%.4f, %.4f) "
                            "xscale=%d yscale=%d wide=%d\n",
                            touchDown ? "move" : "down", fingerX, fingerY, preX, preY, pos[0], pos[1],
                            xScale, yScale, wide ? 1 : 0);
                }
                ++touchSampleCount;
                touchDown = true;
                if (g_touchLog.load(std::memory_order_relaxed)) {
                    LogTouchSample("drag", fingerX, fingerY, surfaceW, surfaceH, pos);
                }
            }
        } else {
            if (touchDown && g_touchLog.load(std::memory_order_relaxed)) {
                // The game's copy of the last drag point lands with this sample, so the
                // release line closes the pair the final drag line opened.
                uint32_t surfaceW = 0, surfaceH = 0;
                AuroraGetSurfaceSize(&surfaceW, &surfaceH);
                LogTouchSample("release", 0.0f, 0.0f, surfaceW, surfaceH, pos);
            }
            if (touchDown) {
                // Release: pos already holds the last drag point, so the latch is just
                // keeping it. A finger that slides off the panel stops being reported,
                // which reads as a release at the edge — the same as lifting there.
                visibleUntilNs = now + kLingerNs;
                if (!InArcade()) touchPulseFrames = kTouchPulseFrames;
                // The trace's release line: the last drag sample's numbers, kept
                // above whether the trace was on for the drag or not.
                if (g_touchTrace.load(std::memory_order_relaxed)) {
                    RT_LOGF(RT_TAG_RUNTIME,
                            "[touchtrace] up frac=(%.4f, %.4f) posPre=(%.4f, %.4f) posPost=(%.4f, %.4f) "
                            "xscale=%d yscale=%d wide=%d\n",
                            touchLastFrac[0], touchLastFrac[1], touchLastPre[0], touchLastPre[1],
                            touchLastPost[0], touchLastPost[1],
                            g_touchXScalePermille.load(std::memory_order_relaxed),
                            g_touchYScalePermille.load(std::memory_order_relaxed),
                            DisplaySettings::GameWidescreen() ? 1 : 0);
                }
                touchSampleCount = 0;
            }
            touchDown = false;
        }
        if (touchPulseFrames > 0) {
            sample.hold |= kWpadA;
            --touchPulseFrames;
        }
    }

    if (now >= visibleUntilNs) return;
    pos[0] = std::clamp(pos[0], -1.0f, 1.0f);
    pos[1] = std::clamp(pos[1], -1.0f, 1.0f);
    sample.pointerValid = true;
    sample.pointer[0] = pos[0];
    sample.pointer[1] = pos[1];
}

bool Sample(uint32_t chan, WiiRemoteInput::KpadSample& sample) {
    if (chan >= PAD_MAX_CONTROLLERS) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    RefreshPadsLocked();
    // Player 1 reads every gamepad straight from SDL (GamepadIntent); the pad route serves players 2-4.
    const bool pad = chan != 0 && g_pads[chan].err == PAD_ERR_NONE;
    if (chan != 0 && !pad) {
        return false;
    }
    AnnounceLocked(chan, pad);
    Intent intent;
    if (pad) {
        intent = PadIntent(g_pads[chan]);
    }
    const auto merge = [&intent](const Intent& other) {
        intent.buttons |= other.buttons;
        intent.shake = intent.shake || other.shake;
        if (other.tilt != 0.0f) {
            intent.tilt = other.tilt;
        }
        if (other.hasImu) {
            intent.hasImu = true;
            intent.imu[0] = other.imu[0];
            intent.imu[1] = other.imu[1];
            intent.imu[2] = other.imu[2];
        }
    };
    if (chan == 0 && !g_keyboardOnAPort) {
        const Intent keys = KeyboardIntent();
        if (keys.buttons != 0 || keys.shake || keys.tilt != 0.0f) g_lastInputWasPad = false;
        merge(keys);
    }
    if (chan == 0) {
        const Intent pads = GamepadIntent();
        if (pads.buttons != 0 || pads.shake || pads.tilt != 0.0f) g_lastInputWasPad = true;
        merge(pads);
        merge(TouchIntent());
    }
    // No InputBlocked() check here: the startup cover must still see A/2, and frame_input.cpp / kpad.cpp blank the
    // game's copy after that check.
    sample = {};
    sample.hold = intent.buttons;
    if (chan == 0) g_lastButtons.store(intent.buttons, std::memory_order_relaxed);
    ApplyMotion(g_motion[chan], intent, sample);
    if (chan == 0) UpdatePointer(sample);
    return true;
}

void ReloadPadLayouts() {
    // Parse off to the side first; the mutex is held only to publish.
    auto fresh = std::make_shared<const std::array<PadLayout, kPadStyleCount>>(BuildPadLayouts());
    std::lock_guard<std::mutex> lock(g_layoutsMutex);
    g_layouts = std::move(fresh);
}

int PadStyleOf(SDL_Gamepad* gamepad) { return static_cast<int>(StyleFor(gamepad)); }

const char* PadStyleName(int style) {
    return style >= 0 && style < kPadStyleCount ? kPadStyleNames[style] : nullptr;
}

const char* PadActionKey(int action) {
    return action >= 0 && action < Keybinds::kActionCount ? kPadActionKeys[action] : nullptr;
}

const char* PadDefaultBinding(int style, int action) {
    return style >= 0 && style < kPadStyleCount && action >= 0 && action < Keybinds::kActionCount
               ? kPadDefaults[action][style]
               : nullptr;
}

uint32_t LastButtons() { return g_lastButtons.load(std::memory_order_relaxed); }

// Save states: the per-port shake and tilt motion (the rest is read live from the pads each frame).
void SaveState(::SaveState::Writer& out) {
    std::lock_guard<std::mutex> lock(g_mutex);
    out.Pod(g_motion);
}
void LoadState(::SaveState::Reader& in) {
    std::lock_guard<std::mutex> lock(g_mutex);
    in.Pod(g_motion);
}
} // namespace VirtualRemote
