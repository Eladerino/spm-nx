#pragma once
#include <string>

// Built-in updater. A packaged game has engine/version.txt ("v1.0.5"); at start the latest GitHub release is
// checked in the background (curl, which Windows 10+ and Linux both ship). Install() downloads that release,
// unpacks it, and hands over to a small script that copies it over the game folder once the game has quit, then
// starts the game again. Saves, settings, mods and the disc are not in the download, so they are kept.
namespace Updater {
// Verifying/Applying are distinct states (mirroring the self-updater core) so the
// Switch glue can show them instead of folding them into Downloading.
enum class State { Off, Checking, UpToDate, Available, Downloading, Verifying, ReadyToApply, Applying, Failed };
void Start();               // the background check, once (does nothing without version.txt or when turned off)
State GetState();
std::string Current();      // "v1.0.5", empty for a development build
std::string Latest();       // the newer release's tag while State::Available
void Install();             // download in the background; on success the game quits into the update script
bool Applied();             // true after a successful apply; the new NRO is on disk
void DeclineRestart();      // decline the restart offer: the update stays staged
bool CheckEnabled();
void SetCheckEnabled(bool on);
// While State::Failed: one line on what went wrong and what the player can do about it, for the
// menu's help text. Empty when the backend cannot tell causes apart; the menu then shows its
// generic retry line.
std::string FailHelp();
} // namespace Updater
