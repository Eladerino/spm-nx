#pragma once
// gpu60 direct staging (dkdirectstage) + snapshot elimination (nosnapcopy):
// pure decision logic, host-tested in switch/tests/gpu60_stage_test.cpp.
// No deko3d/WebGPU types here; wgpu_encode.cpp and Aurora common.cpp map
// their objects onto these plain values (usage bits are webgpu.h's,
// static-asserted at the deko use site).
//
// Design (gpu60-next-designs-2026-12-12.md): Aurora copies four staging
// arenas (vertex/uniform/index/storage) into four single shared buffers at
// the start of every batch, 0.180-0.862 GPU ms/f measured, plus one
// full-target EFB snapshot copy (~0.70 ms/f) before a clearing resolve.
// Both toggles default off and are separate: either can be flown, graded
// and rejected alone.
#include <cstdint>
#include <cstring>

namespace swdk::gpu60stage {

// webgpu.h WGPUBufferUsage values (asserted in wgpu_encode.cpp)
constexpr uint64_t kUsageMapWrite = 0x2, kUsageCopySrc = 0x4, kUsageCopyDst = 0x8;

// Aurora buffer labels (gfx/common.cpp initialize): three frame slots
// "Staging Buffer 0..2", and the four shared destinations. The label is
// only one of several facts the eligibility gate requires; usage, offsets
// and sizes must also match the end_batch copy shape exactly, and anything
// else falls back to the real copy.
inline bool is_staging_label(const char* label) {
    return label && std::strncmp(label, "Staging Buffer ", 15) == 0 && label[15] >= '0' &&
           label[15] <= '9' && label[16] == '\0';
}
// Arena index in end_batch order, or -1 when the buffer is not a shared one.
inline int shared_arena(const char* label) {
    if (!label) return -1;
    if (!std::strcmp(label, "Shared Vertex Buffer")) return 0;
    if (!std::strcmp(label, "Shared Uniform Buffer")) return 1;
    if (!std::strcmp(label, "Shared Index Buffer")) return 2;
    if (!std::strcmp(label, "Shared Storage Buffer")) return 3;
    return -1;
}

// Interpolation fail-safe: slot inheritance under frame interpolation was
// never proven on hardware (the shipped Switch configuration zeroes
// interpolation on a 60 Hz display), so direct staging stands down to the
// real copies whenever interpolation is configured active, rather than
// owing a validation that cannot be flown. Counted on the [g60stage] line.
inline bool direct_stage_enabled(bool toggle, uint32_t interpolationFps) {
    return toggle && interpolationFps == 0;
}

struct StageCopyFacts {
    const char* srcLabel = "";
    const char* dstLabel = "";
    uint64_t srcSize = 0, dstSize = 0;
    uint64_t srcOffset = 0, dstOffset = 0, size = 0;
    uint64_t srcUsage = 0, dstUsage = 0;
};
// The exact end_batch copy shape, and nothing wider: a staging slot into a
// shared buffer at offset 0, no more than the destination, from a
// 256-aligned arena offset (the arenas are MiB-aligned, so uniform/storage
// offset alignment is preserved under the remap), with the WHOLE
// destination fitting inside the staging buffer from that offset (binds
// may bind the full shared extent, not just the used bytes).
inline int stage_copy_arena(const StageCopyFacts& f) {
    const int arena = shared_arena(f.dstLabel);
    if (arena < 0 || !is_staging_label(f.srcLabel)) return -1;
    if (!(f.srcUsage & kUsageMapWrite) || !(f.srcUsage & kUsageCopySrc)) return -1;
    if (!(f.dstUsage & kUsageCopyDst)) return -1;
    if (f.dstOffset != 0 || f.size == 0 || f.size > f.dstSize || f.dstSize == 0) return -1;
    if (f.srcOffset % 256 != 0 || f.srcOffset > f.srcSize) return -1;
    if (f.dstSize > f.srcSize - f.srcOffset) return -1;
    return arena;
}

// The live remap: shared buffer -> (staging slot, arena offset), updated at
// copy replay time under the queue mutex, i.e. in submit order. The first
// encoder of a batch sets it from the batch's own copies; interpolation and
// native slots submitted after inherit it; the next batch's copies replace
// it. A copy from a DIFFERENT staging slot first clears every arena, so an
// arena the new batch left empty (no copy) has no remap and binds the
// shared destination, which is exactly the un-copied original semantics,
// and no remap can ever point at a slot the producer has rotated back to.
struct RemapTable {
    struct Entry {
        const void* dst = nullptr;
        const void* src = nullptr;
        uint64_t srcOffset = 0;
        bool valid = false;
    };
    Entry entries[4];
    const void* source = nullptr;
    void clear() {
        for (Entry& e : entries) e = Entry{};
        source = nullptr;
    }
    // Note a batch copy's staging slot; true when it changed (and the old
    // remaps were dropped). Called for real copies too, so turning the
    // toggle off cannot leave a stale remap behind an empty arena.
    bool note_source(const void* src) {
        if (source == src) return false;
        clear();
        source = src;
        return true;
    }
    void set(int arena, const void* src, const void* dst, uint64_t srcOffset) {
        if (arena < 0 || arena >= 4) return;
        entries[arena] = Entry{dst, src, srcOffset, true};
    }
    void erase(int arena) {
        if (arena >= 0 && arena < 4) entries[arena] = Entry{};
    }
    const Entry* find(const void* dst) const {
        if (!dst) return nullptr;
        for (const Entry& e : entries)
            if (e.valid && e.dst == dst) return &e;
        return nullptr;
    }
    bool active() const {
        for (const Entry& e : entries)
            if (e.valid) return true;
        return false;
    }
};

// nosnapcopy gate. The direct path already exists and runs whenever a
// resolve has no clear: pass End barrier, then the EFB is sampled directly
// by the conversion/blit, and only the NEXT pass applies the clear, so
// nothing writes the EFB in between. v1 skips the snapshot only for the
// measured shape: single-sampled, onscreen, a distinct resolve target,
// and a FULL-target snapshot rectangle (the 1280x720 copy in the census).
// The full-rectangle condition also keeps the resolve uniform bit-identical
// to the snapshot path's when the snapshot is target-sized; cropped
// snapshots keep the copy rather than argue about float UV rounding.
enum class Nosnap : int {
    kKeepOff = 0,      // toggle off: the original path, uncounted
    kSkip = 1,         // sample the EFB directly
    kKeepMsaa = 2,
    kKeepOffscreen = 3,
    kKeepSameTexture = 4,
    kKeepCropped = 5,
    kKeepMissing = 6,  // no resolve target or no copy source
};
struct NosnapFacts {
    bool on = false;
    bool offscreen = false;
    bool sameTexture = false;
    bool fullRect = false;
    bool hasTarget = false;
    bool hasSource = false;
    uint32_t msaaSamples = 1;
};
inline Nosnap nosnap_decide(const NosnapFacts& f) {
    if (!f.on) return Nosnap::kKeepOff;
    if (!f.hasTarget || !f.hasSource) return Nosnap::kKeepMissing;
    if (f.msaaSamples != 1) return Nosnap::kKeepMsaa;
    if (f.offscreen) return Nosnap::kKeepOffscreen;
    if (f.sameTexture) return Nosnap::kKeepSameTexture;
    if (!f.fullRect) return Nosnap::kKeepCropped;
    return Nosnap::kSkip;
}
}  // namespace swdk::gpu60stage
