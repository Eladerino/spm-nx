#include "touch_settings.h"

#include "runtime_config.h"

#include <algorithm>
#include <atomic>
#include <mutex>

namespace TouchSettings {
namespace {
std::array<std::atomic<int>, kCount> g_values{};
std::once_flag g_loaded;
std::atomic<unsigned> g_revision{1};
std::atomic<int> g_request{0};

int Clamp(int id, int value) { return std::clamp(value, 0, kDefs[size_t(id)].steps - 1); }

void Load() {
    std::call_once(g_loaded, [] {
        for (int i = 0; i < kCount; ++i)
            g_values[size_t(i)] = Clamp(i, RuntimeConfigFile::TouchSetting(kDefs[size_t(i)].key, kDefs[size_t(i)].value));
    });
}
} // namespace

int Get(Id id) noexcept {
    Load();
    return g_values[size_t(id)].load(std::memory_order_relaxed);
}

void Set(Id id, int value) {
    Load();
    value = Clamp(id, value);
    if (g_values[size_t(id)].exchange(value) == value) return;
    RuntimeConfigFile::SetTouchSetting(kDefs[size_t(id)].key, value);
    ++g_revision;
}

void ResetDefaults() {
    for (int i = 0; i < kCount; ++i) Set(static_cast<Id>(i), kDefs[size_t(i)].value);
}

unsigned Revision() noexcept { return g_revision.load(); }

void Ask(Request request) noexcept { g_request = static_cast<int>(request); }
Request TakeRequest() noexcept { return static_cast<Request>(g_request.exchange(0)); }

} // namespace TouchSettings
