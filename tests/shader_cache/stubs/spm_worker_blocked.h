#pragma once
// Host-test stand-in for switch/include/spm_worker_blocked.h: no timing.
#include <cstdint>

enum SpmWorkerBlockedSite : uint32_t { kSpmBlockedShader = 6 };
class SpmWorkerBlockedScope {
public:
    explicit SpmWorkerBlockedScope(SpmWorkerBlockedSite) noexcept {}
};
