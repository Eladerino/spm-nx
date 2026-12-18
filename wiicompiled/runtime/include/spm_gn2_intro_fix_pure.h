#pragma once
// Pure word classification for the gn2_01 intro wait fix, split out so host
// tests can cover it without guest memory. US0 / relF prelink only: the two
// script words at the anchor are either the retail wall-clock wait, the
// frame-paced replacement, or something else entirely (another region, an
// unloaded or different module). Only the exact retail pair is ever written;
// no other-region address is guessed.
#include <cstdint>

namespace SpmGn2IntroFixPure {

constexpr uint32_t kAnchor = 0x80D5BFA8u;
constexpr uint32_t kRetailOp = 0x0001000Au;    // wait_msec, one argument
constexpr uint32_t kRetailArg = 1000u;         // 1000 ms of wall clock
constexpr uint32_t kFixedOp = 0x00010009u;     // wait_frm, one argument
constexpr uint32_t kFixedArg = 63u;            // frames, see the Tick comment

enum class Words { Retail, Fixed, Other };

inline Words Classify(uint32_t op, uint32_t arg) {
    if (op == kRetailOp && arg == kRetailArg) return Words::Retail;
    if (op == kFixedOp && arg == kFixedArg) return Words::Fixed;
    return Words::Other;
}

}  // namespace SpmGn2IntroFixPure
