// Host test for the quick character / Pixl choice logic and the SDL shim's
// button edge detection. No guest, no libnx: both headers are pure.
//   c++ -std=c++17 -Wall -Wextra switch/tests/quick_cycle_test.cpp -o /tmp/quick-cycle-test
#include <cstdio>

#include "../../wiicompiled/runtime/include/spm_quick_cycle.h"
#include "../sdl3_shim/sdl3_shim_button_edges.h"

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}
using SpmQuickCycle::PouchSlot;
}  // namespace

int main() {
    // Pixls: slot order after the current one, wrapping, skipping the
    // empty, the not-selectable and Tippi.
    const PouchSlot pixls[16] = {
        {true, 221}, {true, 222}, {false, 223}, {true, 220},
        {true, 224}, {},          {true, 225},
    };
    Check(SpmQuickCycle::NextPixlId(pixls, 16, 221) == 222, "pixl next");
    Check(SpmQuickCycle::NextPixlId(pixls, 16, 222) == 224, "pixl skips not-selectable and Tippi");
    Check(SpmQuickCycle::NextPixlId(pixls, 16, 225) == 221, "pixl wraps");
    Check(SpmQuickCycle::NextPixlId(pixls, 16, 0) == 221, "pixl none in use starts at first");
    Check(SpmQuickCycle::NextPixlId(pixls, 16, 999) == 221, "pixl current in no slot starts at first");
    Check(SpmQuickCycle::NextPixlId(pixls, 16, 223) == 224, "pixl current not selectable moves on");

    const PouchSlot one[16] = {{true, 221}};
    Check(SpmQuickCycle::NextPixlId(one, 16, 221) == 0, "pixl only one is a no-op");
    Check(SpmQuickCycle::NextPixlId(one, 16, 0) == 0, "pixl fewer than two is a no-op");
    const PouchSlot none[16] = {};
    Check(SpmQuickCycle::NextPixlId(none, 16, 0) == 0, "pixl empty pouch");
    const PouchSlot dup[16] = {{true, 221}, {true, 221}, {true, 220}};
    Check(SpmQuickCycle::NextPixlId(dup, 16, 221) == 0, "pixl duplicates count once");
    const PouchSlot dup2[16] = {{true, 221}, {true, 221}, {true, 222}};
    Check(SpmQuickCycle::NextPixlId(dup2, 16, 221) == 222, "pixl duplicate is not cycled to");
    Check(SpmQuickCycle::NextPixlId(nullptr, 16, 221) == 0, "pixl null");

    // Characters: the slot must hold its own character and be selectable.
    const PouchSlot chars[4] = {{true, 216}, {true, 217}, {false, 218}, {true, 219}};
    Check(SpmQuickCycle::NextCharacterIndex(chars, 4, 0) == 1, "hero next");
    Check(SpmQuickCycle::NextCharacterIndex(chars, 4, 1) == 3, "hero skips not-selectable");
    Check(SpmQuickCycle::NextCharacterIndex(chars, 4, 3) == 0, "hero wraps");
    const PouchSlot mario[4] = {{true, 216}};
    Check(SpmQuickCycle::NextCharacterIndex(mario, 4, 0) == -1, "hero only Mario is a no-op");
    const PouchSlot wrong[4] = {{true, 216}, {true, 219}};
    Check(SpmQuickCycle::NextCharacterIndex(wrong, 4, 0) == -1, "hero slot must hold its character");
    Check(SpmQuickCycle::NextCharacterIndex(chars, 4, -1) == -1, "hero bad current");
    Check(SpmQuickCycle::NextCharacterIndex(chars, 4, 4) == -1, "hero current out of range");

    // Button edges: prime without events, then one change per transition.
    Sdl3ShimButtonEdges edges = {};
    uint64_t effective = 0;
    Check(sdl3_shim_button_edges_update(&edges, 0x5, true, &effective) == 0 && effective == 0x5,
          "edges first sample primes, no spurious downs");
    Check(sdl3_shim_button_edges_update(&edges, 0x5, true, &effective) == 0, "edges stable");
    Check(sdl3_shim_button_edges_update(&edges, 0x7, true, &effective) == 0x2 && effective == 0x7,
          "edges one down");
    Check(sdl3_shim_button_edges_update(&edges, 0x2, true, &effective) == 0x5 && effective == 0x2,
          "edges two ups");
    Check(sdl3_shim_button_edges_update(&edges, 0x2, false, &effective) == 0x2 && effective == 0,
          "edges disconnect releases held buttons");
    Check(sdl3_shim_button_edges_update(&edges, 0, false, &effective) == 0, "edges still disconnected");
    Check(sdl3_shim_button_edges_update(&edges, 0x8, true, &effective) == 0 && effective == 0x8,
          "edges reconnect primes again");
    Check(sdl3_shim_button_edges_update(&edges, 0, true, &effective) == 0x8 && effective == 0,
          "edges release after reconnect");

    if (failures != 0) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("quick cycle test: all checks passed\n");
    return 0;
}
