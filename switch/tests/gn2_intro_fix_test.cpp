// Host test for the gn2_01 intro wait word classification.
//   c++ -std=c++20 -Wall -Wextra -Werror gn2_intro_fix_test.cpp -o t && ./t
#include "../../wiicompiled/runtime/include/spm_gn2_intro_fix_pure.h"

#include <cstdio>

int main() {
    using namespace SpmGn2IntroFixPure;
    int failures = 0;
    auto check = [&](bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    };
    check(kAnchor == 0x80D5BFA8u, "anchor");
    check(Classify(0x0001000Au, 1000u) == Words::Retail, "retail pair");
    check(Classify(0x00010009u, 63u) == Words::Fixed, "fixed pair");
    // Half-matches and near misses are never written.
    check(Classify(0x0001000Au, 63u) == Words::Other, "retail op fixed arg");
    check(Classify(0x00010009u, 1000u) == Words::Other, "fixed op retail arg");
    check(Classify(0x0001000Au, 999u) == Words::Other, "arg 999");
    check(Classify(0x0001000Au, 1001u) == Words::Other, "arg 1001");
    check(Classify(0x00010009u, 70u) == Words::Other, "arg 70 not ours");
    check(Classify(0x00010009u, 1u) == Words::Other, "poll wait_frm 1");
    check(Classify(0u, 0u) == Words::Other, "zeroed");
    check(Classify(0x0002000Au, 1000u) == Words::Other, "argc differs");
    if (!failures) std::printf("gn2_intro_fix_test: all checks passed\n");
    return failures ? 1 : 0;
}
