// The Switch backend for the built-in updater (wiicompiled/runtime/include/updater.h),
// over the shared cross-port self-updater core (switch/source/self_updater.{h,cpp}).
// It replaces the old inert stub:
// Current() now reports the baked version, so the Options > Game update rows appear, and
// the row's taps drive the core. Everything is menu-triggered, by design:
// Start() only stores the core's config -- no check, no thread, no sockets at boot.
// Sockets, the download and the staged apply all happen inside the core, on its worker,
// only after a tap. Merge-never-replace is the core's rule table below: UserData/ (but
// for its button_icons/) and game/ are Deny, everything else in the release zip
// Overwrites, NRO last (core-side).

// The card folder this build owns: the normal build's /switch/spm-nx, or the
// trainer build's own folder (SPM_TRAINER, set by switch/cmake/SpmSwitch.cmake).
// Every save, config, cache, log and profile path hangs off this root, so a
// trainer build can never touch the normal build's folder.
#ifndef SPM_APP_ROOT
#define SPM_APP_ROOT "/switch/spm-nx"
#endif

#include "updater.h"

#include "aurora_events.h"  // ExitForAuroraWindowClose(): the clean shutdown route (§4)
#include "self_updater.h"

#include <switch.h>  // appletRestartProgram (libnx services/applet.h)

#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>

#ifndef SPM_BAKED_VERSION
#define SPM_BAKED_VERSION ""
#endif
// CMake passes SPM_BAKED_VERSION as a bare token (0.1.2-beta); stringize it in two steps
// so the macro expands before it is quoted.
#define SPM_UPD_STR_(x) #x
#define SPM_UPD_STR(x) SPM_UPD_STR_(x)

namespace Updater {
namespace {

// The runtime root, in the exact form spm_switch_init.cpp exports it as
// WIICOMPILED_RUNTIME_DIR (kRoot, no "sdmc:" prefix: fsdevMountSdmc makes the SD card
// the default device). Read once at Start(); the strings live in statics because the
// core keeps the Config's pointers.
const std::string& InstallRoot() {
    static const std::string root = [] {
        const char* env = std::getenv("WIICOMPILED_RUNTIME_DIR");
        return std::string(env != nullptr && env[0] != '\0' ? env : SPM_APP_ROOT);
    }();
    return root;
}

const std::string& CaCertPath() {
    static const std::string path = InstallRoot() + "/cacert.pem";
    return path;
}

// The updater may never write UserData/ (saves, settings, caches, logs) or game/ (the
// player's own dump). The one exception is UserData/button_icons/: the release ships
// those files and nothing of the player's lives there, so without it new prompt icons
// only arrived by hand. Longest prefix wins in the core, so the exception beats the
// Deny above it. Overwrite only replaces and adds: icons a release dropped stay put.
const selfupd::FileRule kFileRules[] = {
    {"UserData/", selfupd::RuleMode::Deny},
    {"UserData/button_icons/", selfupd::RuleMode::Overwrite},
    {"game/", selfupd::RuleMode::Deny},
};

// The restart offer, Phase 2. The chain-load that used to fire here unconditionally
// is gone: it crashed the Sphaira forwarder's in-process reload (the loader dies
// while SPM threads are live and curl sessions open; investigation section 7),
// so the apply path no longer asks any loader for anything.
bool g_restartRequested = false;  // the player accepted the offer (Update tap at ReadyToApply)
bool g_restartFired = false;      // appletRestartProgram already attempted for this apply
bool g_manualLogged = false;      // the applied-without-restart line, logged once

// Post-apply observation, polled from GetState()/Install() on the menu's own cadence
// (the builder polls GetState() several times a frame; this is one atomic snapshot
// read plus, once, the restart). Never blocks, never runs on the core's worker.
// The restart fires ONLY when the player accepted the offer. Without an accepted
// restart the applied update simply waits: the player relaunches by hand, or taps
// Update again to restart now.
void ObserveApplied() {
    if (!selfupd::applied()) return;
    if (!g_restartRequested) {
        if (!g_manualLogged) {
            g_manualLogged = true;
            std::fprintf(stderr, "[updater] update applied; restart the game manually or tap Update to restart now\n");
        }
        return;
    }
    if (g_restartFired) return;
    g_restartFired = true;
    std::fprintf(stderr, "[updater] update applied; restarting into the new version via appletRestartProgram\n");
    std::fflush(stderr);
    // appletRestartProgram(NULL, 0): no buffer. The existing spm_switch_restart_program()
    // wrapper is NOT reused: its buffer is the Prepare-graphics resume token, and the
    // restarted boot must not try to resume a sweep. The buffer is UserChannel launch
    // data, not argv, so it does not touch the argc==1 rule. Proven under the forwarder
    // by the F2 probe re-fly (fix checkpoint part 19): clean exit, new pid, same title,
    // no error dialog. The caller is expected to exit after a successful request; the
    // applet service relaunches the title and the kernel reclaims this process.
    const Result rc = appletRestartProgram(NULL, 0);
    if (R_FAILED(rc)) {
        std::fprintf(stderr, "[updater] appletRestartProgram failed (rc 0x%x); staying in game, tap Update to retry\n", rc);
        g_restartFired = false;
        g_restartRequested = false;
        return;
    }
    std::fprintf(stderr, "[updater] appletRestartProgram rc 0x%x, exiting for the restart\n", rc);
    ExitForAuroraWindowClose();
}

} // namespace

void Start() {
#if defined(SPM_TRAINER)
    return;  // the trainer never updates: it lives in its own folder, and it must
             // not be able to replace itself with the normal build
#endif
    // init() only: stores the config in the core. No check, no thread, no sockets --
    // the menu-triggered-only rule overrides the desktop updater's boot check,
    // so the existing call site in InitializeRuntimeSettings() stays and stays inert.
    static std::once_flag once;
    std::call_once(once, [] {
        selfupd::Config cfg{};
        cfg.repo = "Eladerino/spm-nx";
        cfg.app_id = "spm-nx";
        cfg.user_agent = "spm-nx-updater/1.0 (+https://github.com/Eladerino/spm-nx)";
        cfg.endpoint = selfupd::Endpoint::List;
        // The exact name every release so far has used. Largest-zip matching would pick a
        // symbols or debug zip if one were ever attached to the same release.
        cfg.asset_match = selfupd::AssetMatch::ExactTemplate;
        cfg.asset_template = "spm-nx-{tag}.zip";
        cfg.baked_version = SPM_UPD_STR(SPM_BAKED_VERSION);
        cfg.compare = selfupd::compare_semver_prerelease;
        cfg.channel = nullptr;
        cfg.install_root = InstallRoot().c_str();
        cfg.zip_prefix = "switch/spm-nx/";
        cfg.nro_name = "spm-nx.nro";
        cfg.file_rules = kFileRules;
        cfg.file_rule_count = sizeof(kFileRules) / sizeof(kFileRules[0]);
        cfg.default_mode = selfupd::RuleMode::Overwrite;
        cfg.cacert_path = CaCertPath().c_str();
        cfg.auto_download = true;  // a check that finds a release chains into its download
        selfupd::init(cfg);
    });
}

State GetState() {
#if defined(SPM_TRAINER)
    return State::Off;
#endif
    const selfupd::Status st = selfupd::status();
    switch (st.state) {
    case selfupd::State::Checking: return State::Checking;
    case selfupd::State::UpToDate: return State::UpToDate;
    case selfupd::State::Available: return State::Available;
    case selfupd::State::Downloading: return State::Downloading;
    case selfupd::State::Verifying: return State::Verifying;
    case selfupd::State::Applying: return State::Applying;
    case selfupd::State::Failed: return State::Failed;
    case selfupd::State::ReadyToApply:
        // The core reports a completed apply as ReadyToApply + applied(); observing it
        // here is what fires the chain-load (§4), once. Before completion this is the
        // staged-and-validated state the builder offers as the restart tap.
        ObserveApplied();
        return State::ReadyToApply;
    case selfupd::State::Idle:
    default: return State::Off;
    }
}

std::string Current() {
#if defined(SPM_TRAINER)
    return {};  // no baked version, so the menu shows no update rows at all
#else
    return SPM_UPD_STR(SPM_BAKED_VERSION);
#endif
}

std::string Latest() { return selfupd::status().latest; }

void Install() {
#if defined(SPM_TRAINER)
    return;
#endif
    // The row tap, dispatched on the CORE state (the header folds Idle into Off,
    // so the dispatch needs the core's Idle/UpToDate/Failed distinction).
    switch (selfupd::status().state) {
    case selfupd::State::Idle:
    case selfupd::State::UpToDate:
    case selfupd::State::Failed:
        g_restartRequested = false;
        g_restartFired = false;
        g_manualLogged = false;
        selfupd::request_check();  // auto_download chains a hit into the download
        break;
    case selfupd::State::Available:
        selfupd::request_download();
        break;
    case selfupd::State::ReadyToApply:
        // Tapping Update at ReadyToApply ACCEPTS the restart offer: apply (if not
        // already applied) and restart into the new version once the apply lands.
        // The decline path is DeclineRestart(), on the separate Later row.
        g_restartRequested = true;
        if (!selfupd::applied()) {
            selfupd::request_apply();  // completion is observed via ObserveApplied()
        } else {
            ObserveApplied();  // already applied (e.g. restart failed last time): restart now
        }
        break;
    case selfupd::State::Checking:
    case selfupd::State::Downloading:
    case selfupd::State::Verifying:
    case selfupd::State::Applying:
        break;  // work already in flight; the tap changes nothing
    }
}

// The player declined the restart offer (the Later row): the update stays staged
// (update-staging/ + update.zip + update-pending.txt on disk), the game keeps
// running the old build, and the offer is made again on the next boot by
// resume_staged(). No apply, no restart, nothing else changes.
void DeclineRestart() {
    std::fprintf(stderr, "[updater] restart declined; update stays staged, offer again on next boot\n");
}

bool Applied() { return selfupd::applied(); }

// The desktop toggle persists an auto-check-at-boot preference; on Switch that would
// mean checking at boot, which the menu-triggered-only rule forbids, and an inert
// toggle would be a lying control -- so the row is suppressed in the Switch builder
// (#if !defined(__SWITCH__) in settings_overlay.cpp) and the backend reports off.
bool CheckEnabled() { return false; }
void SetCheckEnabled(bool) {}

// The core keeps why it failed; the menu used to say "Couldn't connect" for all of them, so a
// full SD card or a bad release zip read as a network problem and the log only said
// FailReason=7. Io covers a short write, a size or hash mismatch and a failed rename.
std::string FailHelp() {
    using R = selfupd::FailReason;
    switch (selfupd::status().reason) {
    case R::Offline: return "Couldn't connect. Check the internet connection, then tap Update to try again.";
    case R::Http: return "GitHub didn't answer properly. Tap Update to try again later.";
    case R::Tls: return "The secure connection failed. If cacert.pem is missing from the spm-nx folder, copy it from the release zip.";
    case R::Parse: return "GitHub's answer couldn't be read. Tap Update to try again later.";
    case R::AssetMissing: return "The newest release has no Switch download yet. Try again later.";
    case R::Io: return "The download couldn't be saved or didn't match. Check the SD card has free space, then tap Update to try again.";
    case R::Layout:
    case R::Policy: return "The release zip isn't laid out as expected, so nothing was changed. Update by hand from the release page.";
    case R::Cancelled: return "The update was stopped. Tap Update to start again.";
    case R::None:
    default: return {};
    }
}

} // namespace Updater
