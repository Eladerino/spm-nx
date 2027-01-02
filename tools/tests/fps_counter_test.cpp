// The touch FPS counter's number and dot (runtime/include/fps_counter.h).
#include "fps_counter.h"

#include <cstdio>

static int g_checks = 0, g_failed = 0;
static void Check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) { ++g_failed; std::printf("FAILED: %s\n", what); }
}

int main() {
    fps_counter::Readout r;
    r.Update(0, 0, 60, false, 0);
    Check(r.shown == -1, "nothing timed yet");
    r.Update(59.94, 59.94, 60, true, 1000);
    Check(r.shown == 60 && !r.slow, "59.94 reads as 60, full speed");
    r.Update(41.0, 41.0, 60, true, 1200);
    Check(r.shown == 60 && !r.slow, "holds still for half a second");
    r.Update(48.4, 48.4, 60, true, 1500);
    Check(r.shown == 48 && r.slow, "then follows, and says it is slow");
    r.Update(56.5, 56.5, 60, true, 2000);
    Check(r.shown == 57 && r.slow, "nearly there is still slow");
    r.Update(58.5, 58.5, 60, true, 2500);
    Check(r.shown == 59 && !r.slow, "back at full speed");
    r.Update(56.5, 56.5, 60, true, 3000);
    Check(!r.slow, "a small dip does not flicker the dot");
    r.Update(120.0, 60.0, 120, true, 3500);
    Check(r.shown == 120 && r.slow, "120 made of repeats is not 120 of motion");
    r.Update(120.0, 119.0, 120, true, 4000);
    Check(r.shown == 120 && !r.slow, "real 120");
    r.Update(1.0e9, 1.0e9, 60, true, 4500);
    Check(r.shown == 999, "never wider than three digits");
    r.Update(60, 60, 60, false, 5000);
    Check(r.shown == -1, "starts over when timing does");
    std::printf("fps_counter: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
