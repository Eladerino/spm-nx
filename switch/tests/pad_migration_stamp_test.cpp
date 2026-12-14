// Host test for the one-time pad binding migration on a fresh Switch install.
// The header is pure, so this compiles the real decision logic with no guest.
//   c++ -std=c++17 -Wall -Wextra switch/tests/pad_migration_stamp_test.cpp -o /tmp/pad-stamp-test
#include <array>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "../../wiicompiled/runtime/include/pad_binding_migration.h"

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

// Two of the twelve actions are enough: the logic only compares each value
// against its own default.
const std::array<std::string_view, 12> kKeys{"jump", "action", "k2", "k3", "k4", "k5",
                                             "k6",   "k7",     "k8", "k9", "k10", "k11"};
const std::array<std::string_view, 12> kDefaults{"a", "b", "", "", "", "", "", "", "", "", "", ""};

// What a fresh Switch Config.toml looks like to the migration: the seed's
// [video] block and no [gamepad] section at all.
std::vector<std::string> FreshSwitchFile() {
    return {"[video]", "resolution_multiplier = 1.5", "frame_interpolation_fps = 0", "aspect_mode = 1", ""};
}
}  // namespace

int main() {
    using PadBindingMigration::Outcome;
    PadBindingMigration::Facts facts;
    facts.switchSeed = true;

    // Launch 1: nothing to migrate and, by design, nothing stamped.
    std::vector<std::string> lines = FreshSwitchFile();
    Check(PadBindingMigration::MigrateGamepadLines(lines, kKeys, kDefaults, facts).outcome == Outcome::kNoBindings,
          "fresh file: no bindings");

    // The player remaps jump in the menu. Without the stamp the writer now
    // adds, launch 2 swaps the binding they just chose.
    std::vector<std::string> unstamped = lines;
    unstamped.insert(unstamped.end(), {"[gamepad]", "nintendo_jump = \"x\""});
    PadBindingMigration::Result before = PadBindingMigration::MigrateGamepadLines(unstamped, kKeys, kDefaults, facts);
    Check(before.outcome == Outcome::kRotated, "unstamped remap is rotated (the bug this guards)");

    // With the writer's stamp in place, launch 2 leaves the binding alone.
    std::vector<std::string> stamped = lines;
    stamped.insert(stamped.end(), {"[gamepad]", "pad_bindings_frame = \"positional\"", "nintendo_jump = \"x\""});
    const std::vector<std::string> original = stamped;
    PadBindingMigration::Result after = PadBindingMigration::MigrateGamepadLines(stamped, kKeys, kDefaults, facts);
    Check(after.outcome == Outcome::kAlreadyStamped, "stamped remap is left alone");
    Check(stamped == original, "stamped file is not rewritten");

    if (failures == 0) std::printf("pad migration stamp test: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
