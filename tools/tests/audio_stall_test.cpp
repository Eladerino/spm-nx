// The output stream after a long background: a queue that stays full means the stream died,
// and only a reopen brings the sound back. Short fullness is not death.
#include "audio_stall.h"

#include <cstdio>

using namespace std::chrono_literals;
using audio_stall::Clock;
using audio_stall::StallWatch;

static int g_checks = 0, g_failed = 0;
static void Check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) { ++g_failed; std::printf("FAILED: %s\n", what); }
}

int main() {
    const Clock::time_point start{1000s};

    // A healthy stream: the queue is under the limit, nothing ever fires.
    {
        StallWatch watch;
        for (int i = 0; i <= 100; ++i)
            Check(!watch.Observe(false, start + i * 100ms), "no reopen while the queue drains");
    }

    // A brief full queue (a hitch, a route change) is not a dead stream.
    {
        StallWatch watch;
        Check(!watch.Observe(true, start), "first full check only starts the clock");
        Check(!watch.Observe(true, start + 500ms), "half a second full is not death");
        Check(!watch.Observe(true, start + 1999ms), "just under the limit is not death");
        Check(!watch.Observe(false, start + 2000ms), "clearing the queue resets the watch");
        Check(!watch.Observe(true, start + 2001ms), "a new stall starts over");
        Check(!watch.Observe(true, start + 3500ms), "interrupted stalls do not add up");
    }

    // A queue that stays full past the limit asks for exactly one reopen.
    {
        StallWatch watch;
        Check(!watch.Observe(true, start), "stall starts");
        Check(!watch.Observe(true, start + 1999ms), "still just under");
        Check(watch.Observe(true, start + 2000ms), "two seconds full: reopen");
        // The reopened stream is dead too (the route itself is gone): the watch must not
        // churn, but it must retry once the cooldown has passed.
        Check(!watch.Observe(true, start + 2100ms), "a fresh stall after the reopen starts over");
        Check(!watch.Observe(true, start + 4100ms), "stalled again, but inside the cooldown");
        Check(!watch.Observe(true, start + 11999ms), "still inside the cooldown");
        Check(watch.Observe(true, start + 12000ms), "cooldown over and still stalled: retry");
    }

    // The stall has to be continuous from the latest start, even across a reopen.
    {
        StallWatch watch;
        Check(!watch.Observe(true, start), "stall starts");
        Check(watch.Observe(true, start + 2500ms), "reopen fires");
        Check(!watch.Observe(false, start + 2600ms), "queue drains on the new stream");
        Check(!watch.Observe(true, start + 3000ms), "a later stall starts fresh");
        Check(!watch.Observe(true, start + 5000ms), "two seconds, but the cooldown still holds");
        Check(watch.Observe(true, start + 12500ms), "past the cooldown: reopen again");
    }

    // Reset forgets both the stall and the last reopen.
    {
        StallWatch watch;
        Check(!watch.Observe(true, start), "stall starts");
        Check(watch.Observe(true, start + 2000ms), "reopen fires");
        watch.Reset();
        Check(!watch.Observe(true, start + 2100ms), "after reset the stall starts over");
        Check(watch.Observe(true, start + 4100ms), "after reset there is no cooldown");
    }

    // No output to open: one try a second, not one with every 3 ms block, and at once again after a reset.
    {
        audio_stall::OpenRetry retry;
        int tries = 0;
        for (auto now = start; now < start + 10s; now += 3ms)
            if (retry.Allowed(now)) { ++tries; retry.Failed(now); }
        Check(tries == 10, "ten seconds without an output: ten tries");
        retry.Reset();
        Check(retry.Allowed(start + 10s), "after an open that worked the next one doesn't wait");
    }

    std::printf("audio_stall: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
