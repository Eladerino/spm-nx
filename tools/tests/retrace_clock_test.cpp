// The game's screen clock after a stall: short ones are made up, long ones (another app in front) are not.
#include "retrace_clock.h"

#include <cstdio>
#include <initializer_list>

using namespace std::chrono_literals;
using retrace_clock::Clock;

static int g_checks = 0, g_failed = 0;
static void Check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) { ++g_failed; std::printf("FAILED: %s\n", what); }
}

// How many ticks AdvanceDueRetraces would hand the game at once at `now`, asking before every tick as it does.
static int Due(Clock::time_point last, std::chrono::nanoseconds interval, Clock::time_point now) {
    int due = 0;
    for (; due < 1000000; ++due) {
        last = retrace_clock::LastTick(last, interval, now);
        if (now < last + interval) break;
        last += interval;
    }
    return due;
}

int main() {
    const Clock::time_point start{1000s};
    const std::chrono::nanoseconds tick = 16666us;
    Check(Due(start, tick, start + 10ms) == 0, "no tick before its time");
    Check(Due(start, tick, start + 17ms) == 1, "one tick when it is due");
    Check(Due(start, tick, start + 100ms) == 6, "a hitch is made up");
    Check(Due(start, tick, start + 500ms) == 30, "half a second is made up");
    for (const auto away : {501ms, 2000ms, 30000ms, 3600000ms, 86400000ms}) {
        Check(Due(start, tick, start + away) == 1, "one tick after a long time away");
        const auto last = retrace_clock::LastTick(start, tick, start + away);
        Check((last - start) % tick == 0ns, "on the old grid");
        Check(last + tick <= start + away && start + away < last + 2 * tick, "the latest tick is the one due");
    }
    for (const auto interval : {20000000ns, 16683350ns, 8333000ns, 2083000ns})  // PAL, a V-Sync lock, sped up 2 and 8 times
        Check(Due(start, interval, start + 60s) == 1, "the same at every speed");
    Check(Due(start, 600ms, start + 550ms) == 0, "never early, however long the interval");
    Check(retrace_clock::LastTick(start, 0ns, start + 60s) == start, "no interval, no change");
    // Back in the game: the ticks after the first come at the usual pace.
    const auto back = start + 45s;
    auto last = retrace_clock::LastTick(start, tick, back) + tick;
    int ticks = 0;
    for (auto now = back; now < back + 1s; now += 1ms)
        while (now >= (last = retrace_clock::LastTick(last, tick, now)) + tick) { last += tick; ++ticks; }
    Check(ticks >= 59 && ticks <= 61, "60 ticks in the first second back");
    std::printf("retrace_clock: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
