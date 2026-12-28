#pragma once
// Which CPU cores the game should keep to, from each core's top clock (0 = unknown). Empty: all of them.
//
// Threads inherit the choice, so it has to leave room for all of them: the game, the frame worker, the pipeline
// builders, the audio mixer. A phone whose "slow" cores are nearly as quick as the rest has none to avoid. The
// Galaxy S25 is one: 2 cores at 4.47 GHz and 6 at 3.53. Avoiding the lowest clock there squeezed every thread
// onto the 2. Checked by tools/tests/run_host_tests.sh.

#include <algorithm>
#include <cstddef>
#include <vector>

namespace RuntimePlatform {

inline std::vector<int> FastCores(const std::vector<long>& topClock) {
    constexpr size_t kEnough = 4;
    long lowest = 0, highest = 0;
    for (const long clock : topClock) {
        if (clock > 0 && (lowest == 0 || clock < lowest)) lowest = clock;
        highest = std::max(highest, clock);
    }
    if (lowest == 0 || lowest * 4 >= highest * 3) return {};  // within a quarter of the fastest: not a slow core
    std::vector<int> fast;
    for (size_t cpu = 0; cpu < topClock.size(); ++cpu)
        if (topClock[cpu] > lowest) fast.push_back(static_cast<int>(cpu));
    return fast.size() >= kEnough ? fast : std::vector<int>{};
}

} // namespace RuntimePlatform
