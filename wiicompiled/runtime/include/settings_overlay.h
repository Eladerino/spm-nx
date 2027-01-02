#pragma once

#include <aurora/aurora.h>
#include <aurora/event.h>
#include "spm_port.h"
#include "wii_remote_input.h"

namespace settings_overlay {
// Apply persistent controller settings once Aurora has discovered host devices.
void InitializeRuntimeSettings() noexcept;
// Draw the F10 settings bar before each Aurora present.
void HandleEvents(const AuroraEvent* events) noexcept;
void Draw() noexcept;
// The first remote's buttons, before the game reads them: HOME opens Options, which then takes the input.
void FilterMenuInput(uint32_t chan, WiiRemoteInput::KpadSample& sample) noexcept;
// The L3/R3 radial is up: the sticks aim the ring, so the emulated IR
// pointer (virtual_remote.cpp) must not be aimed by them meanwhile.
bool RadialMenuOpen() noexcept;
bool BootSequenceRunning() noexcept;
void NotifyStrapInputAccepted() noexcept;
// WPAD bits to add to the game's input this read: while the boot sequence
// runs under the black overlay, A and 2 are tapped for the game until its
// logo sequence hands over to the title (see the .cpp).
uint32_t StartupAutoPressBits() noexcept;
void AdvancePresentedFrame() noexcept;
uint64_t PresentedFrames() noexcept;
#if SPM_TOUCH_UI
// A phone's side of the menus, called from the app's UI thread (android_bridge.cpp).
// A finger while a menu is up: phase 0 down, 1 move, 2 up, 3 cancelled; fractions of the screen.
void TouchInput(int id, int phase, float x, float y) noexcept;
// How far a camera cutout reaches in from the left and right, as fractions of the width.
void SetTouchInsets(float left, float right) noexcept;
// The on-screen menu button and the phone's Back: opens Options, or steps back out of it.
void MenuButton() noexcept;
// The on-screen swap buttons: the next character or Pixl, or the ring, as the row says.
void QuickSwap(bool pixl) noexcept;
// What is up, as bits: 1 Options, 2 the ring, 4 the start-up cover, 8 Prepare graphics running.
uint32_t OverlayState() noexcept;
#endif
// Put host controllers back to a neutral state before the process ends.
void ReleaseControllers() noexcept;
// FPS counter on or off (the Android menu sets it through JNI); saved to Config.toml.
void SetShowFps(bool show) noexcept;
bool ShowFps() noexcept;
// A frame-time graph under the FPS counter, off by default. Saved to Config.toml.
void SetFrameGraph(bool show) noexcept;
bool FrameGraph() noexcept;
// V-Sync: presents wait for the display, and the game's clock follows its refresh (hle/vi.cpp).
// Off by default. Saved to Config.toml.
void SetVSync(bool enabled) noexcept;
bool VSync() noexcept;
// Animated tiles (spinning coins, ? blocks...), on by default. Saved to Config.toml.
void SetSpinningCoins(bool enabled) noexcept;
bool SpinningCoins() noexcept;
// Render scale: 1 = 480 lines, 0 = the window's (screen's) own resolution. Saved to Config.toml.
void SetRenderScale(float scale) noexcept;
float RenderScale() noexcept;
// DisplaySettings' aspect (4:3, 16:9, Fill), including a change not yet applied. Saved to Config.toml.
void SetAspect(int32_t mode) noexcept;
int32_t Aspect() noexcept;
} // namespace settings_overlay
