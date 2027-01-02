#include "spm_minus_gate.h"
#include <cstdio>

int main() {
    int failed = 0;
    const auto check = [&failed](bool ok, const char* what) { if (!ok) { ++failed; std::printf("FAIL %s\n", what); } };
    bool opened = false;
    {   // A tap: nothing while down, then Minus for a few reads.
        SpmMinusGate g;
        for (uint64_t t = 1000; t < 1200; t += 16) check(!g.Read(true, t, opened) && !opened, "quiet while down");
        check(g.Read(false, 1200, opened) && !opened, "tap reads as Minus on release");
        check(g.Read(false, 1232, opened), "for more than one read");
        check(!g.Read(false, 1260, opened), "then lets go");
    }
    {   // A hold: opens once, and is never Minus.
        SpmMinusGate g;
        int opens = 0, minus = 0;
        for (uint64_t t = 0; t < 2000; t += 16) { minus += g.Read(true, t, opened); opens += opened; }
        for (uint64_t t = 2000; t < 2200; t += 16) { minus += g.Read(false, t, opened); opens += opened; }
        check(opens == 1, "opens once");
        check(minus == 0, "a hold is not Minus");
        for (uint64_t t = 2200; t < 3000; t += 16) { g.Read(true, t, opened); opens += opened; }
        check(opens == 2, "a second hold opens again");
    }
    std::printf("minus_gate: %d failed\n", failed);
    return failed != 0;
}
