// Which cores the game keeps to on real phones' chips (runtime/include/platform/fast_cores.h).
#include "platform/fast_cores.h"

#include <cstdio>

static int g_checks = 0, g_failed = 0;
static void expect(const char* chip, const std::vector<long>& megahertz, const std::vector<int>& want) {
    ++g_checks;
    if (RuntimePlatform::FastCores(megahertz) == want) return;
    ++g_failed;
    std::printf("FAILED %s\n", chip);
}

int main() {
    expect("Snapdragon 8 Elite (S25): no slow cores", {3532, 3532, 3532, 3532, 3532, 3532, 4473, 4473}, {});
    expect("Snapdragon 8 Gen 3: skip the 2 small ones", {2265, 2265, 3148, 3148, 3148, 2956, 2956, 3301}, {2, 3, 4, 5, 6, 7});
    expect("Snapdragon 8 Gen 2: skip the 3 small ones", {2016, 2016, 2016, 2803, 2803, 2803, 2803, 3187}, {3, 4, 5, 6, 7});
    expect("Snapdragon 845: skip the 4 small ones", {1766, 1766, 1766, 1766, 2803, 2803, 2803, 2803}, {4, 5, 6, 7});
    expect("2 big and 6 small: 2 cores can't hold every thread", {1804, 1804, 1804, 1804, 1804, 1804, 2208, 2208}, {});
    expect("all the same", {2000, 2000, 2000, 2000}, {});
    expect("clocks can't be read", {0, 0, 0, 0}, {});
    expect("nothing known", {}, {});
    std::printf("fast_cores: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
