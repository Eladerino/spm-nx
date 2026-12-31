#include "spm_port.h"

// The Diagnostics switches on a phone. On the Switch they live in the deko3d renderer
// (switch/deko/device.cpp), next to checks that only mean something there. The ones that belong to
// the shared runtime and Aurora are here, behind the same swdk:: calls the Options page already
// makes, and kept in spm_diag.txt beside Config.toml in dk_diag.txt's own key=0/1 format.
#if SPM_TOUCH_UI

#include "gx_worker.h"
#include "runtime_config.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

extern "C" {
void spm_pose_log_set(bool);
void spm_wii_suppress_set(bool);
void spm_rtt_log_set(bool);
void spm_dlprobe_set(bool);
void spm_hitindex_set(bool);
void spm_reverboff_set(bool);
void spm_godmode_set(bool);
void spm_gxdedup_set(bool);
void spm_applymemo_set(bool);
void spm_sealdefer_set(bool);
void aurora_zfl_set_lazy(bool);
void spm_dcnosync_set(bool);
void aurora_spm_widen_log(bool);
void spm_stage_wings_set(bool);
void spm_omni_set(bool);
void spm_invtexq_set(bool);
void spm_natnosync_set(bool);
void spm_gxspin_set(bool);
void spm_gxsvclate_set(bool);
void spm_pmsmemo_set(bool);
void spm_input_record_set(bool);
void spm_input_replay_set(const char*);
}
namespace aurora::gfx {
void stage_timers_set_enabled(bool on) noexcept;
void stage_time_print_now();
}
namespace aurora::gx {
void nsmbw_set_mtx_log(bool on);
void nsmbw_set_uv_log(bool on);
void nsmbw_mtxlog_flush();
namespace fifo {
void nsmbw_set_no_merge(int mode);
void nsmbw_set_array_reupload(bool on);
void vcache_set_enabled(bool on) noexcept;
void set_decode_thread_requested(bool on) noexcept;
}
}
namespace settings_overlay {
uint64_t PresentedFrames() noexcept;
}

namespace swdk {
bool diag_get(const char* key);
namespace {

void ApplyGxMode();
std::string g_replayFile;  // padreplay=<file in Logs>; empty: the last recording
struct Switch {
    const char* key;
    bool on;  // the default
    void (*apply)(bool);
};
// The defaults: what the Switch ships with, except the two extra threads. Those were proven on the
// console's three fixed cores; a phone's big and little cores are another matter, so they stay off
// until a phone has run them (Options > Diagnostics turns them on). The no-wait switches do
// nothing until the GX worker is on.
constexpr Switch kSwitches[] = {
    {"nomerge", false, [](bool on) { aurora::gx::fifo::nsmbw_set_no_merge(on ? 1 : 0); }},
    {"arrayup", false, aurora::gx::fifo::nsmbw_set_array_reupload},
    {"uvlog", false, aurora::gx::nsmbw_set_uv_log},
    {"mtxlog", false, aurora::gx::nsmbw_set_mtx_log},
    {"poselog", false, spm_pose_log_set},
    {"rttlog", false, spm_rtt_log_set},
    {"widelog", false, aurora_spm_widen_log},  // from spm_diag.txt only
    {"wings", true, spm_stage_wings_set},      // actors waiting past the 4:3 edge (stage_wings.h)
    {"omni", false, spm_omni_set},             // analog movement prototype (omni_move.h)
    {"perftimer", false, [](bool on) { aurora::gfx::stage_timers_set_enabled(on); }},
    {"dlprobe", false, spm_dlprobe_set},
    {"reverboff", false, spm_reverboff_set},
    {"godmode", false, spm_godmode_set},
    {"wiisuppress", true, spm_wii_suppress_set},
    {"pmsmemo", true, spm_pmsmemo_set},
    {"hitindex", true, spm_hitindex_set},
    {"applymemo", true, spm_applymemo_set},
    {"sealdefer", true, spm_sealdefer_set},
    {"zfreezelazy", true, aurora_zfl_set_lazy},
    {"gxdedup", false, spm_gxdedup_set},
    {"dcnosync", true, spm_dcnosync_set},
    {"invtexq", true, spm_invtexq_set},
    {"natnosync", true, spm_natnosync_set},
    {"gxspin", true, spm_gxspin_set},
    {"gxsvclate", true, spm_gxsvclate_set},
    {"vcache", false, [](bool on) { aurora::gx::fifo::vcache_set_enabled(on); }},
    {"cpthread", false, [](bool on) { aurora::gx::fifo::set_decode_thread_requested(on); }},
    // The input recorder (input_recorder.h), from spm_diag.txt only, as on the Switch.
    {"padrec", false, spm_input_record_set},
    {"padreplay", false, [](bool on) { spm_input_replay_set(on ? g_replayFile.c_str() : nullptr); }},
    {"gxworker", false, [](bool) { ApplyGxMode(); }},
    {"gxdefer", false, [](bool) { ApplyGxMode(); }},
    {"gxthread", false, [](bool) { ApplyGxMode(); }},
};
constexpr size_t kSwitchCount = sizeof(kSwitches) / sizeof(kSwitches[0]);
std::array<std::atomic<bool>, kSwitchCount> g_on{};

int Find(const char* key) {
    for (size_t i = 0; i < kSwitchCount; ++i)
        if (std::strcmp(kSwitches[i].key, key) == 0) return int(i);
    return -1;
}

void ApplyGxMode() {
    GxWorker::RequestMode(diag_get("gxthread")  ? GxWorker::Mode::Threaded
                          : diag_get("gxdefer")  ? GxWorker::Mode::Deferred
                          : diag_get("gxworker") ? GxWorker::Mode::Immediate
                                                 : GxWorker::Mode::Off);
}
} // namespace

std::string diag_path() { return RuntimeConfigFile::PathToUtf8(RuntimeConfigFile::ApplicationDataDirectory() / "spm_diag.txt"); }

bool diag_get(const char* key) {
    const int i = Find(key);
    return i >= 0 && g_on[size_t(i)].load();
}

bool diag_set(const char* key, bool on) {
    const int i = Find(key);
    if (i < 0) return false;
    g_on[size_t(i)] = on;
    kSwitches[i].apply(on);
    return true;
}

void diag_reset_defaults() {
    for (const Switch& s : kSwitches) diag_set(s.key, s.on);
}

uint64_t diag_present_count() { return settings_overlay::PresentedFrames(); }
void log_flush() { std::fflush(stderr); }

void diag_flush_all(const char* reason) {
    aurora::gx::nsmbw_mtxlog_flush();
    if (diag_get("perftimer")) aurora::gfx::stage_time_print_now();
    std::fprintf(stderr, "[diag] logs flushed (%s) at present %llu\n", reason ? reason : "",
                 static_cast<unsigned long long>(diag_present_count()));
    log_flush();
}

// Before the game starts: the defaults, then spm_diag.txt's lines over them. "key=0" is off, any
// other value or a bare key is on, '#' starts a comment; a key this build doesn't know is left be.
void diag_init() {
    std::array<bool, kSwitchCount> want{};
    for (size_t i = 0; i < kSwitchCount; ++i) want[i] = kSwitches[i].on;
    std::ifstream file(diag_path());
    std::string line;
    while (std::getline(file, line)) {
        line = line.substr(0, line.find('#'));
        const size_t start = line.find_first_not_of(" \t\r");
        if (start == std::string::npos) continue;
        const size_t end = line.find_first_of(" \t\r=", start);
        const int i = Find(line.substr(start, end == std::string::npos ? end : end - start).c_str());
        if (i < 0) continue;
        const size_t equals = line.find('=', start);
        const size_t value = equals == std::string::npos ? equals : line.find_first_not_of(" \t\r", equals + 1);
        want[size_t(i)] = value == std::string::npos || line[value] != '0';
        if (value != std::string::npos && std::strcmp(kSwitches[i].key, "padreplay") == 0) {
            const std::string name = line.substr(value, line.find_last_not_of(" \t\r") + 1 - value);
            g_replayFile = name == "0" || name == "1" ? "" : name;
        }
    }
    std::string active;
    for (size_t i = 0; i < kSwitchCount; ++i) {
        diag_set(kSwitches[i].key, want[i]);
        active += std::string(i ? " " : "") + kSwitches[i].key + (want[i] ? "=1" : "=0");
    }
    std::fprintf(stderr, "[diag] %s\n", active.c_str());
}

} // namespace swdk
#endif
