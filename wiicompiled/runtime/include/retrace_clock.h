#pragma once

#include <chrono>

// The game's screen clock ticks once every 1/60 s of real time, and a tick that comes late is still delivered,
// so a short stall is made up. A long one must not be: a phone that shows another app stops the game, and on
// coming back every tick it missed was due at once, 60 for each second away, so the game ran at full tilt until
// it had used them up. Pure, so tools/tests/retrace_clock_test.cpp can check it.
namespace retrace_clock {

using Clock = std::chrono::steady_clock;

// The longest stall whose ticks are still made up; a slow load or a hitch stays below it.
inline constexpr std::chrono::milliseconds kMostMadeUp{500};

// The last tick's time to count from at `now`. After a longer stall it moves on to the latest tick but one, so
// exactly one tick is due, and it stays a whole number of intervals from the old one (V-Sync keeps its phase).
inline Clock::time_point LastTick(Clock::time_point last, std::chrono::nanoseconds interval, Clock::time_point now) {
    const std::chrono::nanoseconds behind = now - last;
    if (interval.count() <= 0 || behind <= kMostMadeUp || behind < interval) return last;
    return last + std::chrono::duration_cast<Clock::duration>(interval * (behind / interval - 1));
}

} // namespace retrace_clock
