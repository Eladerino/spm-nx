// Fresh GPU batch gates (2026-12-15 audit survivors), pure so the host test
// can prove them without deko3d or Aurora. All toggles default off.
//
// dkrtcomp / dkdepthcomp: Maxwell hardware framebuffer compression, never
// requested in this tree before (source grep 2026-12-15: the flag appears
// only inside vendored deko3d). Lossless bandwidth, not math, but the copy
// engine is the known hazard: it reads compressed colour slowly and
// compressed depth wrongly (sister-project records, ideas only). So colour
// is the EFB colour image alone, counted at every copy-engine reader, and
// depth is the EFB depth image alone with copy-engine access refused and
// counted (shader reads, the depth conversion and depth peek, stay).
// Offscreen, resolved, display-copy, snapshot and presentation images are
// never compressed in v1: their readers are different and unpriced.
#pragma once

#include <cstdint>
#include <cstring>

namespace swdk::gf15 {

enum class TexClass : uint32_t { kOther, kEfbColor, kEfbDepth };

inline TexClass tex_class(const char* label) {
    if (!label) return TexClass::kOther;
    if (std::strcmp(label, "EFB color") == 0) return TexClass::kEfbColor;
    if (std::strcmp(label, "Depth texture") == 0) return TexClass::kEfbDepth;
    return TexClass::kOther;
}

struct RtFacts {
    TexClass cls;
    bool colorToggle;
    bool depthToggle;
    bool renderAttachment;
    bool canRender;
    bool depthFormat;
    bool is3d;
    uint32_t mips;
    uint32_t layers;
    uint32_t sampleCount;
};

inline bool rt_compress(const RtFacts& f) {
    if (!f.renderAttachment || !f.canRender || f.is3d || f.mips != 1 || f.layers != 1) return false;
    // deko draws single-sampled here, but do not compress a target Aurora
    // asked to multisample: that shape was never in the measured scenes.
    if (f.sampleCount > 1) return false;
    if (f.cls == TexClass::kEfbColor) return f.colorToggle && !f.depthFormat;
    if (f.cls == TexClass::kEfbDepth) return f.depthToggle && f.depthFormat;
    return false;
}

// A compressed depth image must never reach the copy or 2D engine.
inline bool copy_refused(bool hwCompressed, bool depthFormat) { return hwCompressed && depthFormat; }

// dkdynstate: exact equality only. Floats compare by bits, so -0.0 and
// +0.0 are different state and NaN payloads cannot alias.
inline bool bits_equal(const void* a, const void* b, uint32_t n) { return std::memcmp(a, b, n) == 0; }

template <typename T, uint32_t N>
struct DynCache {
    T v[N] = {};
    bool valid = false;
    void seed(const T* x) {
        std::memcpy(v, x, sizeof v);
        valid = true;
    }
    // True when x is already the recorded state (the emit can be skipped).
    bool already(const T* x) {
        if (valid && bits_equal(v, x, sizeof v)) return true;
        seed(x);
        return false;
    }
    void reset() { valid = false; }
};

// copyconvspec: the no-filter blit variant is the generic shader with the
// copy-filter branch removed, exact only when the uniform filter flag is
// zero. Callers that do not prove that keep the generic pipeline.
inline bool copyconv_spec(bool enabled, bool copyFilterActive, bool hasVariant) {
    return enabled && !copyFilterActive && hasVariant;
}

}  // namespace swdk::gf15
