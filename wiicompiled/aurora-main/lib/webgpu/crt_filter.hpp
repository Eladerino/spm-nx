#pragma once

#include "gpu.hpp"

// The CRT filter and vignette (Options > Display) where Dawn draws the picture: the finished game
// picture is copied into the presented image through this instead of the plain copy, and the menus
// are drawn after it, so they stay clean. The Switch has its own copy of the pass
// (switch/deko/wgpu_encode.cpp, crt_present); the tables and the arithmetic are the same.
namespace aurora::webgpu {

// Readies the pass for this viewport of the presented image; false when both steps are 0 and the
// plain copy pipeline should be used. Takes the queue lock: call it outside g_queueSubmitMutex.
bool prepare_crt_filter(int crt, int vignette, const Viewport& viewport, uint32_t surfaceHeight);
// Binds the pass; group 0 is the copy pipeline's own, for the caller to set.
void bind_crt_filter(const wgpu::RenderPassEncoder& pass);
void shutdown_crt_filter() noexcept;

} // namespace aurora::webgpu
