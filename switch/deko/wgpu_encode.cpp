// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of
// the MPL was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
// Aurora's WebGPU commands, drawn by deko3d (wgpu_objects.hpp, switch/README.md "Graphics").
//
// Recording: every command encoder gets an op list. Pass and copy commands are recorded there (with a
// reference on each object they use) instead of going to Dawn; Dawn still sees the encoder, the
// passes' begin and end and the finish, so its own bookkeeping stays valid. Finish turns the op list
// into the command buffer's.
//
// The queue submit replays the op lists into the one deko3d command buffer (dk.h, under queue_mutex())
// and submits it with a fence: one serial per submit. Everything the ops used is kept alive until the
// GPU has passed that serial, and every buffer notes it, so a map waits for the GPU first
// (wgpu_objects.cpp).
//
// Queue writes go through upload space with a copy at the point of the call, as WebGPU orders them.
// The present (aurora_switch_dk_present, from Aurora's surfaceless present) scales Aurora's finished
// picture into a swapchain image with the 2D engine and shows it.
//
// Ordering on the GPU:
//   - copies run on the copy and 2D engines; a full barrier comes before the first of a run of copies
//     and after its last (with the texture and shader caches invalidated, for sampled images and
//     uniform buffers), whatever comes next;
//   - a render pass ends with a fragments barrier and an invalidated texture cache (the next pass
//     samples what this one drew);
//   - a compute pass ends with a full barrier.
#include "spm_worker_blocked.h"
#include "wgpu_objects.hpp"

#include "dk_aurora.h"
#include "gpu60_stage.h"
#include "gpu60_state.h"
#include "gpu_fresh.h"

#include <unordered_set>

#include <algorithm>
#include <cstdio>
#include <cstring>

extern "C" {
WGPUCommandEncoder __real_wgpuDeviceCreateCommandEncoder(WGPUDevice device,
                                                         WGPUCommandEncoderDescriptor const* descriptor);
void __real_wgpuCommandEncoderAddRef(WGPUCommandEncoder encoder);
void __real_wgpuCommandEncoderRelease(WGPUCommandEncoder encoder);
WGPURenderPassEncoder __real_wgpuCommandEncoderBeginRenderPass(WGPUCommandEncoder encoder,
                                                               WGPURenderPassDescriptor const* descriptor);
WGPUComputePassEncoder __real_wgpuCommandEncoderBeginComputePass(WGPUCommandEncoder encoder,
                                                                 WGPUComputePassDescriptor const* descriptor);
WGPUCommandBuffer __real_wgpuCommandEncoderFinish(WGPUCommandEncoder encoder,
                                                  WGPUCommandBufferDescriptor const* descriptor);
void __real_wgpuRenderPassEncoderEnd(WGPURenderPassEncoder pass);
void __real_wgpuRenderPassEncoderAddRef(WGPURenderPassEncoder pass);
void __real_wgpuRenderPassEncoderRelease(WGPURenderPassEncoder pass);
void __real_wgpuComputePassEncoderEnd(WGPUComputePassEncoder pass);
void __real_wgpuComputePassEncoderAddRef(WGPUComputePassEncoder pass);
void __real_wgpuComputePassEncoderRelease(WGPUComputePassEncoder pass);
void __real_wgpuCommandBufferAddRef(WGPUCommandBuffer buffer);
void __real_wgpuCommandBufferRelease(WGPUCommandBuffer buffer);
void __real_wgpuQueueSubmit(WGPUQueue queue, size_t commandCount, WGPUCommandBuffer const* commands);
}

namespace swdk::wg {
namespace {

// ---- recorded commands ---------------------------------------------------------------------------
enum class OpType : uint8_t {
    BeginRender,
    EndRender,
    BeginCompute,
    EndCompute,
    SetRenderPipeline,
    SetComputePipeline,
    SetBindGroup,
    SetVertexBuffer,
    SetIndexBuffer,
    SetViewport,
    SetScissor,
    SetBlendConstant,
    SetStencilReference,
    Draw,
    DrawIndexed,
    Dispatch,
    Copy,
};

struct Op {
    OpType type;
    uint8_t index = 0;  // a bind group or vertex buffer slot, an index format
    uint32_t n = 0;     // dynamic offsets (count), a pass or copy (index)
    void* obj = nullptr;
    union {
        uint32_t u[6];
        float f[6];
        uint64_t q[3];
    };
};

struct PassDesc {
    uint32_t colorCount = 0;
    View* color[8] = {};
    View* resolve[8] = {};
    bool clear[8] = {};
    float clearValue[8][4] = {};
    View* depth = nullptr;
    bool clearDepth = false, clearStencil = false;
    float depthValue = 1.0f;
    uint8_t stencilValue = 0;
};

struct CopyDesc {
    enum Kind : uint8_t { BufferToBuffer, BufferToTexture, TextureToBuffer, TextureToTexture } kind;
    Buf* srcBuf = nullptr;
    Buf* dstBuf = nullptr;
    std::shared_ptr<Buf> srcKeep;  // buffer-to-buffer only: dkdirectstage keeps the staging slot
    uint64_t srcOffset = 0, dstOffset = 0, size = 0;
    uint32_t bytesPerRow = 0, rowsPerImage = 0;  // the buffer side's layout
    Tex* srcTex = nullptr;
    Tex* dstTex = nullptr;
    uint32_t srcMip = 0, dstMip = 0;
    WGPUOrigin3D srcOrigin{}, dstOrigin{};
    WGPUExtent3D extent{};
};

struct Encoder {
    uint64_t id = 0;
    std::vector<Op> ops;
    std::vector<uint32_t> words;  // dynamic offsets
    std::vector<PassDesc> passes;
    std::vector<CopyDesc> copies;
    std::vector<ObjectRef> refs;  // every object the ops use, once
    bool finished = false;
    bool submitted = false;

    template <class T> T* use(const std::shared_ptr<T>& obj) {
        if (!obj) return nullptr;
        if (obj->encoderMark.exchange(id, std::memory_order_relaxed) != id) refs.push_back(obj);
        return obj.get();
    }
    Op& add(OpType type) {
        ops.emplace_back();
        Op& op = ops.back();
        op.type = type;
        memset(op.u, 0, sizeof op.u);
        return op;
    }
};

std::atomic<uint64_t> g_nextEncoderId{1};
Registry<Encoder> g_encoders;
Registry<Encoder> g_commandBuffers;

// Passes: the encoder they record into. Pass commands are the hot path (every draw), so each thread
// keeps its last lookup; any pass begin or release makes every thread look again.
std::shared_mutex g_passMutex;
struct PassRec {
    std::shared_ptr<Encoder> enc;
    uint32_t refs = 1;
};
std::unordered_map<const void*, PassRec> g_passes;
std::atomic<uint64_t> g_passEpoch{1};
struct PassCache {
    const void* handle = nullptr;
    Encoder* enc = nullptr;
    uint64_t epoch = 0;
};
thread_local PassCache t_pass;

void pass_add(const void* pass, std::shared_ptr<Encoder> enc) {
    std::unique_lock<std::shared_mutex> lock(g_passMutex);
    g_passes[pass] = PassRec{std::move(enc), 1};
    g_passEpoch.fetch_add(1, std::memory_order_acq_rel);
}

Encoder* pass_encoder(const void* pass) {
    const uint64_t epoch = g_passEpoch.load(std::memory_order_acquire);
    if (t_pass.handle == pass && t_pass.epoch == epoch) return t_pass.enc;
    std::shared_lock<std::shared_mutex> lock(g_passMutex);
    auto it = g_passes.find(pass);
    Encoder* enc = it == g_passes.end() ? nullptr : it->second.enc.get();
    t_pass = {pass, enc, epoch};
    return enc;
}

void pass_add_ref(const void* pass) {
    std::unique_lock<std::shared_mutex> lock(g_passMutex);
    auto it = g_passes.find(pass);
    if (it != g_passes.end()) it->second.refs++;
}

void pass_release(const void* pass) {
    std::shared_ptr<Encoder> last;
    std::unique_lock<std::shared_mutex> lock(g_passMutex);
    auto it = g_passes.find(pass);
    if (it == g_passes.end() || --it->second.refs != 0) return;
    last = std::move(it->second.enc);
    g_passes.erase(it);
    g_passEpoch.fetch_add(1, std::memory_order_acq_rel);
    lock.unlock();
}

// ---- GPU ordering (under queue_mutex()) -------------------------------------------------------------
bool g_copyRun = false;  // the last GPU work recorded was a copy

// ---- gpupass census (dk.h namespace gp; measurement only, under queue_mutex()) ------------------------
// A segment is the work between two drain barriers. Each one collects the resources it reads and
// writes: textures whole, buffers as byte ranges. At every drain barrier the pending one (the
// previous drain) is classified against the segments on its two sides: needed when the later
// segment reads what the earlier wrote (RAW) or writes what the earlier read or wrote (WAW/WAR),
// unneeded otherwise. A drain with no work since the previous one is back-to-back (the previous
// one already covers it), and a drain whose earlier or later side runs into another list is a
// list edge. Pass-to-pass sampling edges count, per pass, the distinct textures it samples whose
// last writer in this list was a render pass (adjacent: that pass is the segment right before).
struct GpRanges {
    std::vector<std::pair<uint64_t, uint64_t>> v;
    void add(uint64_t lo, uint64_t hi) {
        if (!v.empty() && lo <= v.back().second && hi >= v.back().first) {
            v.back().first = std::min(v.back().first, lo);
            v.back().second = std::max(v.back().second, hi);
        } else if (v.size() < 32) {
            v.emplace_back(lo, hi);
        } else {
            v.back().first = std::min(v.back().first, lo);
            v.back().second = std::max(v.back().second, hi);
        }
    }
    bool overlaps(const GpRanges& o) const {
        for (const auto& a : v)
            for (const auto& b : o.v)
                if (a.first < b.second && b.first < a.second) return true;
        return false;
    }
};
struct GpSeg {
    std::unordered_set<const void*> texR, texW;
    std::unordered_map<const void*, GpRanges> bufR, bufW;
    bool isPass = false, work = false;
    uint32_t ord = 0xFF;
    void clear() {
        texR.clear();
        texW.clear();
        bufR.clear();
        bufW.clear();
        isPass = work = false;
        ord = 0xFF;
    }
};
bool gp_tex_overlap(const std::unordered_set<const void*>& a, const std::unordered_set<const void*>& b) {
    const auto& s = a.size() < b.size() ? a : b;
    const auto& l = a.size() < b.size() ? b : a;
    for (const void* t : s)
        if (l.count(t)) return true;
    return false;
}
bool gp_buf_overlap(const std::unordered_map<const void*, GpRanges>& a,
                    const std::unordered_map<const void*, GpRanges>& b) {
    const auto& s = a.size() < b.size() ? a : b;
    const auto& l = a.size() < b.size() ? b : a;
    for (const auto& kv : s) {
        auto it = l.find(kv.first);
        if (it != l.end() && kv.second.overlaps(it->second)) return true;
    }
    return false;
}
struct GpCensus {
    GpSeg prev, cur;
    bool pending = false, pendingEdge = false, seenBarrier = false;
    uint8_t pendingKind = 0;
    uint32_t segIndex = 0;
    std::unordered_map<const void*, std::pair<uint32_t, bool>> lastWriter;  // texture: segment, by a pass
    bool copyStamped = false;     // this list's open copy run has its CopyBegin stamp
    bool runFromPresent = false;  // the open copy run was opened by the present's blit
};
GpCensus g_gp;

void gp_tex_read(const void* t) {
    if (t) {
        g_gp.cur.texR.insert(t);
        g_gp.cur.work = true;
    }
}
void gp_tex_write(const void* t) {
    if (t) {
        g_gp.cur.texW.insert(t);
        g_gp.cur.work = true;
    }
}
void gp_buf_read(const void* b, uint64_t lo, uint64_t hi) {
    if (b && hi > lo) {
        g_gp.cur.bufR[b].add(lo, hi);
        g_gp.cur.work = true;
    }
}
void gp_buf_write(const void* b, uint64_t lo, uint64_t hi) {
    if (b && hi > lo) {
        g_gp.cur.bufW[b].add(lo, hi);
        g_gp.cur.work = true;
    }
}

// closes the current segment: its sampling edges, then its writes become the last writers
void gp_close_segment(gp::Rec* r) {
    GpSeg& s = g_gp.cur;
    if (s.isPass) {
        uint32_t any = 0, adj = 0;
        for (const void* t : s.texR) {
            auto it = g_gp.lastWriter.find(t);
            if (it == g_gp.lastWriter.end() || !it->second.second) continue;
            any++;
            if (it->second.first + 1 == g_gp.segIndex) adj++;
        }
        r->edgesAny += any;
        r->edgesAdj += adj;
        if (s.ord < gp::kMaxPasses) {
            r->pass[s.ord].sampled = uint32_t(s.texR.size());
            r->pass[s.ord].edgesAny = any;
            r->pass[s.ord].edgesAdj = adj;
        }
    }
    for (const void* t : s.texW) g_gp.lastWriter[t] = {g_gp.segIndex, s.isPass};
}

void gp_classify(gp::Rec* r, uint8_t kind, bool edge, const GpSeg& before, const GpSeg& after) {
    if (edge) {
        r->cenEdge[kind]++;
        return;
    }
    if (gp_tex_overlap(before.texW, after.texR) || gp_buf_overlap(before.bufW, after.bufR)) {
        r->cenRaw[kind]++;
    } else if (gp_tex_overlap(before.texW, after.texW) || gp_buf_overlap(before.bufW, after.bufW) ||
               gp_tex_overlap(before.texR, after.texW) || gp_buf_overlap(before.bufR, after.bufW)) {
        r->cenOther[kind]++;
    } else {
        r->cenNone[kind]++;
    }
}

// a drain barrier was just recorded
void gp_barrier(gp::Bar kind) {
    gp::Rec* r = gp::rec();
    if (!r) return;
    r->bars[kind]++;
    if (g_gp.pending && !g_gp.cur.work) {
        r->cenB2B[kind]++;  // nothing ran since the pending drain: this one adds no ordering
        return;
    }
    gp_close_segment(r);
    if (g_gp.pending) gp_classify(r, g_gp.pendingKind, g_gp.pendingEdge, g_gp.prev, g_gp.cur);
    std::swap(g_gp.prev, g_gp.cur);
    g_gp.cur.clear();
    g_gp.segIndex++;
    g_gp.pending = true;
    g_gp.pendingKind = kind;
    g_gp.pendingEdge = !g_gp.seenBarrier;  // its earlier side began in the previous list
    g_gp.seenBarrier = true;
}

}  // namespace
}  // namespace swdk::wg

namespace swdk {
void gp_census_list_start() {
    using namespace wg;
    g_gp.prev.clear();
    g_gp.cur.clear();
    g_gp.pending = g_gp.pendingEdge = g_gp.seenBarrier = false;
    g_gp.segIndex = 0;
    g_gp.lastWriter.clear();
    g_gp.copyStamped = false;
}
void gp_census_list_end(gp::Rec* r) {
    using namespace wg;
    if (!r) return;
    if (g_gp.cur.work) gp_close_segment(r);
    if (g_gp.pending) r->cenEdge[g_gp.pendingKind]++;  // its later side runs on into the next list
    g_gp.pending = false;
}
}  // namespace swdk

namespace swdk::wg {
namespace {

void copy_begin() {
    const bool gpOn = gp::on();
    if (!g_copyRun) {
        dkCmdBufBarrier(R.cmd, DkBarrier_Full, DkInvalidateFlags_Image);
        if (gpOn) gp_barrier(gp::BarCopyIn);
    }
    if (gpOn && !g_gp.copyStamped) {
        gp::stamp(gp::CopyBegin);
        if (gp::Rec* r = gp::rec()) r->copyRuns++;
        g_gp.copyStamped = true;
    }
    g_copyRun = true;
}

void work_begin() {
    if (g_copyRun) {
        const bool gpOn = gp::on();
        if (gpOn && g_gp.copyStamped) gp::stamp(gp::CopyEnd);
        dkCmdBufBarrier(R.cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Shader);
        if (gpOn) gp_barrier(g_gp.runFromPresent ? gp::BarPresentTail : gp::BarCopyOut);
    }
    g_copyRun = false;
    g_gp.runFromPresent = false;
    g_gp.copyStamped = false;
}

struct Stats {
    uint64_t submits = 0, passes = 0, draws = 0, skippedDraws = 0, dispatches = 0, copies = 0, writes = 0,
             writeBytes = 0, biasedBinds = 0;
};
// queue_mutex(), with the time the GX worker waits for it counted (spm_worker_blocked.h).
std::unique_lock<std::mutex> lock_queue_timed() {
    SpmWorkerBlockedScope blocked(kSpmBlockedQueueLock);
    return std::unique_lock<std::mutex>(queue_mutex());
}

Stats g_stats;  // under queue_mutex()
// ---- gpu60 exact state bundle + copy pool (gpu60_state.h, gpu60_stage.h) ------------------------
// Clean candidate: the six deko state items and dkdirectstage/nosnapcopy as
// flown 2026-12-13, without the measurement suite that priced them (no GPU
// stamps, no per-draw census, no spins, no decode-side item). All default
// off. The toggle mask is snapshotted once per render pass, so the deko off
// path is those relaxed loads per pass plus plain bool checks. Engagement
// counters are plain words in the Replay (queue_mutex) merged into relaxed
// atomics at pass end; the window hook prints and resets them. Removing the
// suite re-rolls code layout, so this binary needs its own anchor flight
// before any default is discussed.
static_assert(gpu60::kBlendOpAdd == DkBlendOp_Add && gpu60::kBlendFactorZero == DkBlendFactor_Zero &&
              gpu60::kBlendFactorOne == DkBlendFactor_One && gpu60::kCompareAlways == DkCompareOp_Always &&
              gpu60::kLogicOpCopy == DkLogicOp_Copy);
enum G60C : uint32_t {
    G60Passes, G60PipeSwitches, G60BindSkipped, G60IbBinds, G60IbKept,
    G60EmptyVbSkips, G60RestartSkips, G60BlendOff, G60DepthOff, G60PipeCompSkipped,
    G60PipeCompTotal, G60Count
};
struct G60Counts { uint64_t v[G60Count] = {}; };
struct G60Global {
    std::atomic<uint64_t> v[G60Count]{};
    std::atomic<uint32_t> lastMask{0};
};
G60Global g_g60;
void g60_merge(const G60Counts& c) {
    for (size_t i = 0; i < G60Count; i++)
        if (c.v[i]) g_g60.v[i].fetch_add(c.v[i], std::memory_order_relaxed);
}
uint32_t g60_mask_now() {
    const auto b = [](const std::atomic<bool>& x, uint32_t bit) {
        return x.load(std::memory_order_relaxed) ? bit : 0u;
    };
    return gpu60::effective_mask(
        g_diag.gpu60State.load(std::memory_order_relaxed),
        b(g_diag.dkBindDedup, gpu60::kBindDedup) | b(g_diag.dkIbKeep, gpu60::kIbKeep) |
            b(g_diag.dkEmptyVb, gpu60::kEmptyVb) | b(g_diag.gxBlendOff, gpu60::kBlendOff) |
            b(g_diag.gxDepthOff, gpu60::kDepthOff) | b(g_diag.dkPipeDedup, gpu60::kPipeDedup));
}
// ---- dkdirectstage (gpu60_stage.h; under queue_mutex()) --------------------------------------
// Aurora's end_batch copies the four staging arenas into the four shared
// buffers, then every consumer binds the shared buffers (static V+S SSBOs,
// dynamic-offset uniforms, the index buffer, tex-copy uniforms). Staging
// and destinations are the same CpuUncached|GpuCached memory, so while the
// toggle is on the copy replay records a remap instead of the copy and the
// bind sites resolve a shared buffer to its staging arena: identical bytes
// at identical relative offsets, same barriers (copy_begin still runs, so
// work_begin still emits Full + Image|Shader invalidate before the draws --
// the CPU wrote uncached and GPU lines from three frames ago are stale;
// that barrier is correctness, not overhead). The copies exist only in a
// batch's first encoder; native slots submitted after inherit the table, a
// split batch submits its own copies and render in one encoder, and a new
// slot's first copy clears the old table (an empty arena binds the shared
// destination, the original semantics). Frame interpolation stands the
// whole thing down to the real copies (gpu60_stage.h fail-safe): its slot
// inheritance was never proven and cannot engage on a 60 Hz display.
// The trap: bind groups do not stamp their buffers' serials, and today the
// staging slot's lastSerial comes from the copy op alone. So every submit
// whose replay resolved a remapped bind stamps the staging slot with that
// submit's serial and keeps it alive until done (stage_stamp_submit);
// without it MapAsync would stop waiting and the CPU could overwrite a
// slot the GPU is still reading. Reads past the used bytes see stale
// staging instead of stale destination; the uniform zero pad covers the
// designed over-read, and the gate requires the whole destination to fit
// the arena. Off path: one plain bool per buffer bind, one relaxed load
// per buffer-to-buffer copy.
static_assert(gpu60stage::kUsageMapWrite == WGPUBufferUsage_MapWrite &&
              gpu60stage::kUsageCopySrc == WGPUBufferUsage_CopySrc &&
              gpu60stage::kUsageCopyDst == WGPUBufferUsage_CopyDst);
gpu60stage::RemapTable g_stageTable;
bool g_stageActive = false;
std::shared_ptr<Buf> g_stageSrcKeep;  // the table's staging slot
std::vector<std::shared_ptr<Buf>> g_stageTouched;  // slots this submit bound
const void* g_stageTouchedLast = nullptr;
uint64_t g_stageBindsPlain = 0;  // merged into the atomics at submit end
struct StageCounts {
    std::atomic<uint64_t> skipped{0}, skippedBytes{0}, batches{0}, binds{0}, submits{0},
        otherCopies{0}, queueWrites{0}, fallbacks{0}, interpStanddowns{0};
};
StageCounts g_stageCounts;
void stage_note_touched() {
    if (g_stageTouchedLast == g_stageTable.source) return;
    g_stageTouchedLast = g_stageTable.source;
    for (const auto& k : g_stageTouched)
        if (k.get() == g_stageTable.source) return;
    if (g_stageSrcKeep) g_stageTouched.push_back(g_stageSrcKeep);
}
// A shared buffer's GPU address under the live remap, or its own. Callers
// gate on g_stageActive so the off path is that one bool.
uint64_t stage_addr(Buf* b, uint64_t offset, bool countBind = true) {
    const gpu60stage::RemapTable::Entry* e = g_stageTable.find(b);
    if (!e || !g_stageSrcKeep) return b->block.gpu + offset;
    stage_note_touched();
    if (countBind) g_stageBindsPlain++;
    return g_stageSrcKeep->block.gpu + e->srcOffset + offset;
}
bool stage_remapped(Buf* b) { return g_stageActive && g_stageTable.find(b) != nullptr; }
// After a submit's encoders replayed, before its flush: stamp and keep
// every staging slot the submit bound (see the trap above).
void stage_stamp_submit(uint64_t serial) {
    if (g_stageBindsPlain) {
        g_stageCounts.binds.fetch_add(g_stageBindsPlain, std::memory_order_relaxed);
        g_stageBindsPlain = 0;
    }
    if (g_stageTouched.empty()) return;
    for (auto& k : g_stageTouched) {
        k->used_by(serial);
        keep_until_done(std::static_pointer_cast<void>(k));
    }
    g_stageCounts.submits.fetch_add(1, std::memory_order_relaxed);
    g_stageTouched.clear();
    g_stageTouchedLast = nullptr;
}
extern "C" void aurora_nosnapcopy_print_and_reset(uint64_t firstFrame, uint64_t lastFrame);
extern "C" void aurora_copyconvspec_print_and_reset(uint64_t firstFrame, uint64_t lastFrame);
// dkrtcomp/dkdepthcomp reader accounting (gpu_fresh.h): every copy/2D-engine
// access to a compressed image is counted; compressed depth is refused.
// Shader reads never come here. Off path is one bool on the texture.
bool gf15_copy_refused(const Tex* t, bool src) {
    if (!t || !t->hwCompressed) return false;
    if (gf15::copy_refused(true, t->fmt.depth)) {
        g_gf15.copyDepthRefused.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    (src ? g_gf15.copyColorSrc : g_gf15.copyColorDst).fetch_add(1, std::memory_order_relaxed);
    return false;
}
extern "C" uint32_t aurora_get_frame_interpolation_fps();
void gpu60_hook_impl(uint64_t firstFrame, uint64_t lastFrame) {
    uint64_t v[G60Count];
    for (size_t i = 0; i < G60Count; i++) v[i] = g_g60.v[i].exchange(0, std::memory_order_relaxed);
    if (v[G60Passes]) {
        std::fprintf(stderr,
                     "[gpu60] frames %llu-%llu mask 0x%02x: passes %llu pipe switches %llu ib binds %llu\n",
                     (unsigned long long)firstFrame, (unsigned long long)lastFrame,
                     g_g60.lastMask.load(std::memory_order_relaxed), (unsigned long long)v[G60Passes],
                     (unsigned long long)v[G60PipeSwitches], (unsigned long long)v[G60IbBinds]);
        std::fprintf(stderr,
                     "[gpu60]   engagement: bind slots skipped %llu ib kept %llu empty-vb skips %llu restart skips "
                     "%llu blend-off targets %llu depth-off pipes %llu pipe components skipped %llu of %llu\n",
                     (unsigned long long)v[G60BindSkipped], (unsigned long long)v[G60IbKept],
                     (unsigned long long)v[G60EmptyVbSkips], (unsigned long long)v[G60RestartSkips],
                     (unsigned long long)v[G60BlendOff], (unsigned long long)v[G60DepthOff],
                     (unsigned long long)v[G60PipeCompSkipped], (unsigned long long)v[G60PipeCompTotal]);
    }
    {
        // [g60stage] every window, toggles on or not: the control arm's
        // map-wait witness is half the dkdirectstage grade (a slot is now
        // held through the draws, so map-wait growth is the main risk).
        const MapWaitStats mw = map_wait_window_take();
        auto take1 = [](std::atomic<uint64_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
        std::fprintf(stderr,
                     "[g60stage] frames %llu-%llu dkdirectstage %d nosnapcopy %d: copies skipped %llu "
                     "(%llu B) batches %llu remapped binds %llu submits stamped %llu other copies "
                     "resolved %llu queue writes redirected %llu fallbacks %llu; map waits %llu "
                     "%.3f ms total %.3f max; interp standdowns %llu\n",
                     (unsigned long long)firstFrame, (unsigned long long)lastFrame,
                     g_diag.dkDirectStage.load(std::memory_order_relaxed) ? 1 : 0,
                     g_diag.noSnapCopy.load(std::memory_order_relaxed) ? 1 : 0,
                     (unsigned long long)take1(g_stageCounts.skipped),
                     (unsigned long long)take1(g_stageCounts.skippedBytes),
                     (unsigned long long)take1(g_stageCounts.batches),
                     (unsigned long long)take1(g_stageCounts.binds),
                     (unsigned long long)take1(g_stageCounts.submits),
                     (unsigned long long)take1(g_stageCounts.otherCopies),
                     (unsigned long long)take1(g_stageCounts.queueWrites),
                     (unsigned long long)take1(g_stageCounts.fallbacks), (unsigned long long)mw.count,
                     double(mw.totalNs) / 1e6, double(mw.maxNs) / 1e6,
                     (unsigned long long)take1(g_stageCounts.interpStanddowns));
    }
    aurora_nosnapcopy_print_and_reset(firstFrame, lastFrame);
    {
        auto take1 = [](std::atomic<uint64_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
        std::fprintf(stderr,
                     "[gf15] frames %llu-%llu dkrtcomp %d dkdepthcomp %d dkdynstate %d copyconvspec %d "
                     "gpupass %d scissornull %d: rt created colour %llu (%llu px) depth %llu (%llu px); "
                     "copy-engine colour src %llu dst %llu blit src %llu depth refused %llu; dyn "
                     "viewport %llu/%llu scissor %llu/%llu blendconst %llu/%llu stencil %llu/%llu "
                     "(skipped/ops)\n",
                     (unsigned long long)firstFrame, (unsigned long long)lastFrame,
                     g_diag.dkRtComp.load(std::memory_order_relaxed) ? 1 : 0,
                     g_diag.dkDepthComp.load(std::memory_order_relaxed) ? 1 : 0,
                     g_diag.dkDynState.load(std::memory_order_relaxed) ? 1 : 0,
                     g_diag.copyConvSpec.load(std::memory_order_relaxed) ? 1 : 0,
                     g_diag.gpuPass.load(std::memory_order_relaxed) ? 1 : 0,
                     g_diag.scissorNull.load(std::memory_order_relaxed) ? 1 : 0,
                     (unsigned long long)g_gf15.rtColorCreated.load(std::memory_order_relaxed),
                     (unsigned long long)g_gf15.rtColorPx.load(std::memory_order_relaxed),
                     (unsigned long long)g_gf15.rtDepthCreated.load(std::memory_order_relaxed),
                     (unsigned long long)g_gf15.rtDepthPx.load(std::memory_order_relaxed),
                     (unsigned long long)take1(g_gf15.copyColorSrc),
                     (unsigned long long)take1(g_gf15.copyColorDst),
                     (unsigned long long)take1(g_gf15.blitColorSrc),
                     (unsigned long long)take1(g_gf15.copyDepthRefused),
                     (unsigned long long)take1(g_gf15.dynVpSkipped), (unsigned long long)take1(g_gf15.dynVpOps),
                     (unsigned long long)take1(g_gf15.dynScSkipped), (unsigned long long)take1(g_gf15.dynScOps),
                     (unsigned long long)take1(g_gf15.dynBlendSkipped),
                     (unsigned long long)take1(g_gf15.dynBlendOps),
                     (unsigned long long)take1(g_gf15.dynStencilSkipped),
                     (unsigned long long)take1(g_gf15.dynStencilOps));
    }
    aurora_copyconvspec_print_and_reset(firstFrame, lastFrame);
}
// Whether the last pipeline bind on this queue carried a depth bias: the zcull invalidate at
// the bind fires on the rising edge into a run of biased binds only (wgpu_encode draw path).
bool g_lastBiasOn = false;

// CPU time of the queue's work since the last pacing line (any thread): the wait for queue_mutex,
// our replay and flush, and Dawn's own submit after it
struct CpuTimes {
    std::atomic<uint64_t> lockWaitNs{0}, replayNs{0}, dawnSubmitNs{0};
};
CpuTimes g_cpu;

// ---- replay (under queue_mutex()) -------------------------------------------------------------------
struct VertexBinding {
    Buf* buf = nullptr;
    uint64_t offset = 0, size = 0;
};

class Replay {
public:
    void run(Encoder& e) {
        m_enc = &e;
        if (code_take_written()) dkCmdBufBarrier(R.cmd, DkBarrier_None, DkInvalidateFlags_Shader);
        for (const Op& op : e.ops) step(op);
    }

private:
    Encoder* m_enc = nullptr;
    bool m_render = false, m_computePass = false, m_skipPass = false;
    Pipe* m_pipe = nullptr;
    bool m_pipeDirty = true, m_bindDirty = true, m_vbDirty = true, m_ibDirty = true, m_stencilDirty = true;
    BindGroup* m_groups[4] = {};
    uint32_t m_offsets[4][8] = {};
    VertexBinding m_vb[16];
    Buf* m_ib = nullptr;
    uint64_t m_ibOffset = 0;
    DkIdxFormat m_ibFormat = DkIdxFormat_Uint16;
    uint8_t m_stencilRef = 0;
    uint32_t m_width = 0, m_height = 0;
    // gpupass / scissornull, read once per pass (begin_render)
    bool m_gp = false, m_sn = false;
    uint8_t m_ord = 0xFF;  // this pass's ordinal in the list's record (0xFF past gp::kMaxPasses)
    gp::Rec* m_rec = nullptr;
    gp::PassInfo* pass_info() { return m_gp && m_ord < gp::kMaxPasses ? &m_rec->pass[m_ord] : nullptr; }

    // gpu60, snapshotted per render pass (begin_render); caches reset per pass
    uint32_t m_g60mask = 0;
    bool m_g60on = false;
    G60Counts m_g60;
    bool m_unormTarget[8] = {};
    gpu60::SlotCache<16> m_uboCache[2], m_ssboCache[2];
    gpu60::SlotCache<32> m_texCache[2];
    bool m_ibBound = false;
    Buf* m_ibBoundBuf = nullptr;
    uint64_t m_ibBoundOffset = 0;
    DkIdxFormat m_ibBoundFormat = DkIdxFormat_Uint16;
    int m_restartState = -1;  // -1 unknown, 0 off, 1 on
    uint32_t m_restartIndex = 0;
    bool m_vtxEmptyBound = false;
    bool m_bValid = false;
    const CompiledStage* m_bVs = nullptr;
    const CompiledStage* m_bFs = nullptr;
    DkRasterizerState m_bRs{};
    DkColorState m_bColor{};
    DkColorWriteState m_bCw{};
    DkBlendState m_bBlend[8]{};
    uint32_t m_bBlendCount = 0;
    DkDepthStencilState m_bDs{};
    DkVtxAttribState m_bAttribs[32]{};
    DkVtxBufferState m_bBuffers[16]{};
    uint32_t m_bAttribCount = 0, m_bBufferCount = 0;
    // dkdynstate (gpu_fresh.h): pass-scoped exact caches, seeded by the
    // begin_render emits; plain counters merged at pass end.
    bool m_dyn = false;
    gf15::DynCache<float, 6> m_dynVp;
    gf15::DynCache<uint32_t, 4> m_dynSc;
    gf15::DynCache<float, 4> m_dynBlend;
    gf15::DynCache<uint32_t, 3> m_dynStencil;
    uint64_t m_dynCounts[8] = {};

    void reset_pass_state() {
        m_pipe = nullptr;
        m_pipeDirty = m_bindDirty = m_vbDirty = m_ibDirty = m_stencilDirty = true;
        for (auto& g : m_groups) g = nullptr;
        for (auto& v : m_vb) v = {};
        m_ib = nullptr;
        m_stencilRef = 0;
        // gpu60: every dedup cache is pass-scoped (the exactness proof in
        // gpu60_state.h); a new pass rebinds everything once.
        for (int i = 0; i < 2; i++) { m_uboCache[i].reset(); m_ssboCache[i].reset(); m_texCache[i].reset(); }
        m_ibBound = false; m_ibBoundBuf = nullptr; m_restartState = -1;
        m_vtxEmptyBound = false; m_bValid = false;
        for (bool& u : m_unormTarget) u = false;
        m_dyn = false;
        m_dynVp.reset(); m_dynSc.reset(); m_dynBlend.reset(); m_dynStencil.reset();
    }

    void step(const Op& op) {
        switch (op.type) {
        case OpType::BeginRender: begin_render(m_enc->passes[op.n]); break;
        case OpType::EndRender: end_render(m_enc->passes[op.n]); break;
        case OpType::BeginCompute:
            work_begin();
            reset_pass_state();
            m_computePass = true;
            break;
        case OpType::EndCompute:
            m_computePass = false;
            dkCmdBufBarrier(R.cmd, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Shader);
            if (gp::on()) gp_barrier(gp::BarCompute);
            break;
        case OpType::SetRenderPipeline:
        case OpType::SetComputePipeline:
            if (m_pipe != op.obj) m_pipeDirty = true;
            m_pipe = static_cast<Pipe*>(op.obj);
            break;
        case OpType::SetBindGroup:
            if (op.index < 4) {
                m_groups[op.index] = static_cast<BindGroup*>(op.obj);
                for (uint32_t i = 0; i < 8; i++) m_offsets[op.index][i] = i < op.n ? m_enc->words[op.u[0] + i] : 0;
                m_bindDirty = true;
            }
            break;
        case OpType::SetVertexBuffer:
            if (op.index < 16) {
                m_vb[op.index] = {static_cast<Buf*>(op.obj), op.q[0], op.q[1]};
                m_vbDirty = true;
            }
            break;
        case OpType::SetIndexBuffer:
            m_ib = static_cast<Buf*>(op.obj);
            m_ibOffset = op.q[0];
            m_ibFormat = DkIdxFormat(op.index);
            m_ibDirty = true;
            break;
        case OpType::SetViewport: {
            if (!m_render || m_skipPass) break;
            if (m_dyn) {
                m_dynCounts[0]++;
                if (m_dynVp.already(op.f)) { m_dynCounts[1]++; break; }
            }
            const DkViewport v = {op.f[0], op.f[1], op.f[2], op.f[3], op.f[4], op.f[5]};
            dkCmdBufSetViewports(R.cmd, 0, &v, 1);
            break;
        }
        case OpType::SetScissor: {
            if (!m_render || m_skipPass) break;
            // diag scissornull: every scissor the game sets becomes 1x1
            const DkScissor s = m_sn ? DkScissor{0, 0, 1, 1} : DkScissor{op.u[0], op.u[1], op.u[2], op.u[3]};
            if (m_dyn) {
                m_dynCounts[2]++;
                const uint32_t x[4] = {s.x, s.y, s.width, s.height};
                if (m_dynSc.already(x)) { m_dynCounts[3]++; break; }
            }
            dkCmdBufSetScissors(R.cmd, 0, &s, 1);
            break;
        }
        case OpType::SetBlendConstant:
            if (m_render && !m_skipPass) {
                if (m_dyn) {
                    m_dynCounts[4]++;
                    if (m_dynBlend.already(op.f)) { m_dynCounts[5]++; break; }
                }
                dkCmdBufSetBlendConst(R.cmd, op.f[0], op.f[1], op.f[2], op.f[3]);
            }
            break;
        case OpType::SetStencilReference:
            m_stencilRef = uint8_t(op.u[0]);
            m_stencilDirty = true;
            break;
        case OpType::Draw:
            if (!draw_ready()) break;
            dkCmdBufDraw(R.cmd, m_pipe->prim, op.u[0], op.u[1], op.u[2], op.u[3]);
            note_sampled_textures();
            g_stats.draws++;
            if (gp::PassInfo* pi = pass_info()) pi->draws++;
            break;
        case OpType::DrawIndexed:
            if (!draw_ready()) break;
            if (!m_ib) {
                g_stats.skippedDraws++;
                break;
            }
            if (m_ibDirty) {
                if (m_gp) gp_buf_read(m_ib, m_ibOffset, m_ib->size);
                dkCmdBufBindIdxBuffer(R.cmd, m_ibFormat,
                                      g_stageActive ? stage_addr(m_ib, m_ibOffset)
                                                    : m_ib->block.gpu + m_ibOffset);
                m_ibBound = true; m_ibBoundBuf = m_ib; m_ibBoundOffset = m_ibOffset; m_ibBoundFormat = m_ibFormat;
                if (m_g60on) m_g60.v[G60IbBinds]++;
                if (m_pipe->strip) {
                    m_restartIndex = m_ibFormat == DkIdxFormat_Uint32 ? 0xFFFFFFFFu : 0xFFFFu;
                    dkCmdBufSetPrimitiveRestart(R.cmd, true, m_restartIndex);
                    m_restartState = 1;
                }
                m_ibDirty = false;
            } else if (m_pipe->strip && m_g60on) {
                // dkibkeep kept the buffer, so the restart a strip needs is
                // ensured here instead of riding the index bind.
                const uint32_t want = m_ibFormat == DkIdxFormat_Uint32 ? 0xFFFFFFFFu : 0xFFFFu;
                if (m_restartState != 1 || m_restartIndex != want) {
                    dkCmdBufSetPrimitiveRestart(R.cmd, true, want);
                    m_restartState = 1; m_restartIndex = want;
                }
            }
            dkCmdBufDrawIndexed(R.cmd, m_pipe->prim, op.u[0], op.u[1], op.u[2], int32_t(op.u[3]), op.u[4]);
            note_sampled_textures();
            g_stats.draws++;
            if (gp::PassInfo* pi = pass_info()) pi->draws++;
            break;
        case OpType::Dispatch:
            dispatch(op.u[0], op.u[1], op.u[2]);
            note_sampled_textures();
            break;
        case OpType::Copy: copy(m_enc->copies[op.n]); break;
        }
    }

    void begin_render(const PassDesc& p) {
        work_begin();
        reset_pass_state();
        m_g60mask = g60_mask_now();
        m_g60on = m_g60mask != 0;
        if (m_g60on) g_g60.lastMask.store(m_g60mask, std::memory_order_relaxed);
        m_gp = false;
        m_sn = g_diag.scissorNull.load(std::memory_order_relaxed);
        m_dyn = g_diag.dkDynState.load(std::memory_order_relaxed);
        m_render = true;
        m_skipPass = false;
        g_stats.passes++;
        DkImageView colors[8];
        const DkImageView* colorPtrs[8];
        uint32_t w = 0, h = 0;
        auto note_size = [&](const View* v) {
            const uint32_t vw = v->tex->level_width(v->baseMip), vh = v->tex->level_height(v->baseMip);
            w = w ? std::min(w, vw) : vw;
            h = h ? std::min(h, vh) : vh;
        };
        for (uint32_t i = 0; i < p.colorCount; i++) {
            View* v = p.color[i];
            if (!v || !v->valid() || !v->tex->fmt.canRender) {
                m_skipPass = true;
                continue;
            }
            colors[i] = v->view;
            m_unormTarget[i] = v->tex->wformat == WGPUTextureFormat_RGBA8Unorm ||
                               v->tex->wformat == WGPUTextureFormat_BGRA8Unorm;
            colors[i].mipLevelCount = 1;
            colorPtrs[i] = &colors[i];
            note_size(v);
        }
        DkImageView depth;
        const bool hasDepth = p.depth != nullptr;
        if (hasDepth) {
            if (!p.depth->valid()) {
                m_skipPass = true;
            } else {
                depth = p.depth->view;
                depth.mipLevelCount = 1;
                note_size(p.depth);
            }
        }
        if (m_skipPass || (p.colorCount == 0 && !hasDepth)) {
            m_skipPass = true;
            SWDK_LOG_LIMITED(16, "replay: a render pass has a target without a deko3d image: its draws are skipped");
            return;
        }
        if (m_g60on) m_g60.v[G60Passes]++;
        if (gp::on() && (m_rec = gp::rec()) != nullptr) {
            m_gp = true;
            m_ord = m_rec->nPasses < gp::kMaxPasses ? uint8_t(m_rec->nPasses) : 0xFF;
            m_rec->nPasses++;
            if (gp::PassInfo* pi = pass_info()) {
                pi->w = w;
                pi->h = h;
                pi->colors = p.colorCount;
                pi->depth = hasDepth ? 1 : 0;
            }
            gp::stamp(gp::PassBegin, m_ord);
            g_gp.cur.isPass = true;
            g_gp.cur.ord = m_ord;
            for (uint32_t i = 0; i < p.colorCount; i++) gp_tex_write(p.color[i]->tex.get());
            if (hasDepth) gp_tex_write(p.depth->tex.get());
        }
        dkCmdBufBindRenderTargets(R.cmd, colorPtrs, p.colorCount, hasDepth ? &depth : nullptr);
        m_width = w;
        m_height = h;
        const DkViewport v = {0.0f, 0.0f, float(w), float(h), 0.0f, 1.0f};
        dkCmdBufSetViewports(R.cmd, 0, &v, 1);
        // diag scissornull: a 1x1 scissor (clears included) for the whole pass
        const DkScissor s = m_sn ? DkScissor{0, 0, 1, 1} : DkScissor{0, 0, w, h};
        dkCmdBufSetScissors(R.cmd, 0, &s, 1);  // (clears are scissored)
        dkCmdBufSetBlendConst(R.cmd, 0.0f, 0.0f, 0.0f, 0.0f);
        if (m_dyn) {
            const float vpf[6] = {v.x, v.y, v.width, v.height, v.near, v.far};
            const uint32_t scu[4] = {s.x, s.y, s.width, s.height};
            const float blf[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            m_dynVp.seed(vpf); m_dynSc.seed(scu); m_dynBlend.seed(blf);
        }
        for (uint32_t i = 0; i < p.colorCount; i++) {
            if (!p.clear[i]) continue;
            const float* c = p.clearValue[i];
            // diag efbclear: the EFB's passes (the only ones with a depth target) clear magenta, so a
            // magenta screen proves the EFB reaches the picture and a black one proves it does not
            static const float kMagenta[4] = {1.0f, 0.0f, 1.0f, 1.0f};
            if (g_diag.efbClear && hasDepth) c = kMagenta;
            if (p.color[i]->tex->fmt.integer) {
                dkCmdBufClearColorUint(R.cmd, i, DkColorMask_RGBA, uint32_t(c[0]), uint32_t(c[1]), uint32_t(c[2]),
                                       uint32_t(c[3]));
            } else {
                dkCmdBufClearColorFloat(R.cmd, i, DkColorMask_RGBA, c[0], c[1], c[2], c[3]);
            }
        }
        if (hasDepth && (p.clearDepth || p.clearStencil)) {
            dkCmdBufClearDepthStencil(R.cmd, p.clearDepth, p.depthValue, p.clearStencil ? 0xFF : 0, p.stencilValue);
        }
    }

    void end_render(const PassDesc& p) {
        m_render = false;
        if (m_skipPass) { m_g60 = G60Counts{}; return; }
        if (m_gp) gp::stamp(gp::PassEnd, m_ord);
        bool resolves = false;
        for (uint32_t i = 0; i < p.colorCount; i++) resolves |= p.resolve[i] && p.resolve[i]->valid();
        if (resolves) {
            // every texture is single-sampled here (wgpu_objects.cpp), so a resolve is a copy
            dkCmdBufBarrier(R.cmd, DkBarrier_Fragments, DkInvalidateFlags_Image);
            if (m_gp) {
                gp_barrier(gp::BarPassEnd);
                gp::stamp(gp::CopyBegin);
                m_rec->copyRuns++;
                g_gp.copyStamped = true;
            }
            for (uint32_t i = 0; i < p.colorCount; i++) {
                View* src = p.color[i];
                View* dst = p.resolve[i];
                if (!dst || !dst->valid()) continue;
                if (m_gp) {
                    m_rec->copies[gp::CopResolve]++;
                    gp_tex_read(src->tex.get());
                    gp_tex_write(dst->tex.get());
                }
                const uint32_t w = std::min(src->tex->level_width(src->baseMip), dst->tex->level_width(dst->baseMip));
                const uint32_t h =
                    std::min(src->tex->level_height(src->baseMip), dst->tex->level_height(dst->baseMip));
                const DkImageView sv = level_view(*src->tex, src->baseMip), dv = level_view(*dst->tex, dst->baseMip);
                const DkImageRect r = {0, 0, 0, w, h, 1};
                if (!gf15_copy_refused(src->tex.get(), true) && !gf15_copy_refused(dst->tex.get(), false))
                    dkCmdBufCopyImage(R.cmd, &sv, &r, &dv, &r, 0);
            }
            g_copyRun = true;
        } else {
            dkCmdBufBarrier(R.cmd, DkBarrier_Fragments, DkInvalidateFlags_Image);
            if (m_gp) gp_barrier(gp::BarPassEnd);
        }
        if (m_g60on) g60_merge(m_g60);
        m_g60 = G60Counts{};
        if (m_dyn) {
            std::atomic<uint64_t>* dst[8] = {&g_gf15.dynVpOps, &g_gf15.dynVpSkipped, &g_gf15.dynScOps,
                                             &g_gf15.dynScSkipped, &g_gf15.dynBlendOps,
                                             &g_gf15.dynBlendSkipped, &g_gf15.dynStencilOps,
                                             &g_gf15.dynStencilSkipped};
            for (int i = 0; i < 8; i++)
                if (m_dynCounts[i]) dst[i]->fetch_add(m_dynCounts[i], std::memory_order_relaxed);
            for (auto& c : m_dynCounts) c = 0;
        }
        m_gp = false;
    }

    bool draw_ready() {
        if (!m_render || m_skipPass || !m_pipe || m_pipe->compute || !m_pipe->valid) {
            g_stats.skippedDraws++;
            return false;
        }
        if (m_pipeDirty) {
            // gpu60 effective state: the diag overrides plus, when their toggles
            // are on, gxblendoff / gxdepthoff (gates in gpu60_state.h). With the
            // bundle off this records exactly the original binds.
            DkRasterizerState rs = m_pipe->rs;
            if (g_diag.cullOff) rs.cullMode = DkFace_None;
            DkColorState color = m_pipe->color;
            DkDepthStencilState ds = m_pipe->ds;
            if (g_diag.depthOff) {
                ds.depthTestEnable = 0;
                ds.depthWriteEnable = 0;
                ds.stencilTestEnable = 0;
            }
            if (m_g60on) {
                m_g60.v[G60PipeSwitches]++;
                if (m_g60mask & gpu60::kBlendOff)
                for (uint32_t i = 0; i < m_pipe->blendCount && i < 8; i++) {
                    const DkBlendState& b = m_pipe->blend[i];
                    const gpu60::BlendFacts f{bool(color.blendEnableMask & (1u << i)), m_unormTarget[i],
                                              uint32_t(color.logicOp), uint32_t(color.alphaCompareOp),
                                              uint32_t(b.colorBlendOp), uint32_t(b.srcColorBlendFactor),
                                              uint32_t(b.dstColorBlendFactor), uint32_t(b.alphaBlendOp),
                                              uint32_t(b.srcAlphaBlendFactor), uint32_t(b.dstAlphaBlendFactor)};
                    if (!gpu60::blend_is_identity(f)) continue;
                    dkColorStateSetBlendEnable(&color, i, false);
                    m_g60.v[G60BlendOff]++;
                }
                if ((m_g60mask & gpu60::kDepthOff) &&
                    gpu60::depth_is_noop(ds.depthTestEnable, ds.depthWriteEnable, ds.stencilTestEnable,
                                         uint32_t(ds.depthCompareOp))) {
                    ds.depthTestEnable = 0;
                    m_g60.v[G60DepthOff]++;
                }
            }
            const bool dedup = (m_g60mask & gpu60::kPipeDedup) && m_bValid;
            // Lazy: the memcmps run only when dedup can actually skip a bind.
            // Eager bool arguments taxed every pipeline bind even with the
            // bundle off (gpu60 reanchor); counters are unchanged.
            auto comp = [&](auto&& sameFn) {
                if (m_g60mask & gpu60::kPipeDedup) m_g60.v[G60PipeCompTotal]++;
                if (!dedup) return false;
                const bool same = sameFn();
                if (same) m_g60.v[G60PipeCompSkipped]++;
                return same;
            };
            if (!comp([&] { return m_bVs == m_pipe->vs && m_bFs == m_pipe->fs; })) {
                const DkShader* shaders[2];
                uint32_t n = 0;
                shaders[n++] = &m_pipe->vs->shader;
                if (m_pipe->fs) shaders[n++] = &m_pipe->fs->shader;
                // stages of the mask without a shader are unbound
                dkCmdBufBindShaders(R.cmd, DkStageFlag_GraphicsMask, shaders, n);
            }
            if (!comp([&] { return std::memcmp(&m_bRs, &rs, sizeof rs) == 0; })) dkCmdBufBindRasterizerState(R.cmd, &rs);
            if (!comp([&] { return std::memcmp(&m_bColor, &color, sizeof color) == 0; })) dkCmdBufBindColorState(R.cmd, &color);
            if (!comp([&] { return std::memcmp(&m_bCw, &m_pipe->colorWrite, sizeof m_bCw) == 0; }))
                dkCmdBufBindColorWriteState(R.cmd, &m_pipe->colorWrite);
            if (m_pipe->blendCount &&
                !comp([&] {
                    return m_bBlendCount == m_pipe->blendCount &&
                           std::memcmp(m_bBlend, m_pipe->blend, m_pipe->blendCount * sizeof(DkBlendState)) == 0;
                }))
                dkCmdBufBindBlendStates(R.cmd, 0, m_pipe->blend, m_pipe->blendCount);
            if (!comp([&] { return std::memcmp(&m_bDs, &ds, sizeof ds) == 0; })) dkCmdBufBindDepthStencilState(R.cmd, &ds);
            {
                // Zcull's per-tile depth range comes from draws without the bias, so a
                // depth-biased decal can lose whole tiles with zcull on: drop the zcull data
                // on the rising edge into a run of biased binds (SwitchWakerHD's fix, their
                // draw.cpp). The counter proves whether SPM ever binds a biased pipeline at
                // all: no Aurora pipeline creator fills a depth bias today, so this may be
                // inert insurance; the present summary prints the count (test build spec B1).
                // gpu60 dedup never skips this block: the rising edge is not state.
                const bool biasOn = m_pipe->rs.depthBiasEnableMask != 0;
                if (biasOn) {
                    ++g_stats.biasedBinds;
                    if (g_diag.zcull && !g_lastBiasOn)
                        dkCmdBufBarrier(R.cmd, DkBarrier_None, DkInvalidateFlags_Zcull);
                }
                g_lastBiasOn = biasOn;
                if (biasOn)
                    dkCmdBufSetDepthBias(R.cmd, m_pipe->depthBias[0], m_pipe->depthBias[1], m_pipe->depthBias[2]);
            }
            {
                // dkemptyvb: deko3d source (gpu_3d_vbo.cpp) proves a zero count
                // writes every attrib fixed 1x32 float and every buffer config
                // 0, so empty-after-empty in one pass is the same hardware state.
                const bool empty = !m_pipe->attribCount && !m_pipe->bufferCount;
                if ((m_g60mask & gpu60::kEmptyVb) && empty && m_vtxEmptyBound) {
                    m_g60.v[G60EmptyVbSkips]++;
                } else if (!comp([&] {
                               return m_bAttribCount == m_pipe->attribCount &&
                                      m_bBufferCount == m_pipe->bufferCount &&
                                      std::memcmp(m_bAttribs, m_pipe->attribs,
                                                  m_pipe->attribCount * sizeof(DkVtxAttribState)) == 0 &&
                                      std::memcmp(m_bBuffers, m_pipe->buffers,
                                                  m_pipe->bufferCount * sizeof(DkVtxBufferState)) == 0;
                           })) {
                    dkCmdBufBindVtxAttribState(R.cmd, m_pipe->attribs, m_pipe->attribCount);
                    dkCmdBufBindVtxBufferState(R.cmd, m_pipe->buffers, m_pipe->bufferCount);
                }
                m_vtxEmptyBound = empty;
            }
            if (!m_pipe->strip) {
                if ((m_g60mask & gpu60::kEmptyVb) && m_restartState == 0) {
                    m_g60.v[G60RestartSkips]++;
                } else {
                    dkCmdBufSetPrimitiveRestart(R.cmd, false, 0);
                    m_restartState = 0;
                }
            }
            // Only dkpipededup reads this snapshot, and its memcmps are
            // count-gated, so copy the used entries only (not the full
            // fixed arrays on every pipeline bind for any bundle item).
            if (m_g60mask & gpu60::kPipeDedup) {
                m_bValid = true; m_bVs = m_pipe->vs; m_bFs = m_pipe->fs;
                m_bRs = rs; m_bColor = color; m_bCw = m_pipe->colorWrite; m_bDs = ds;
                m_bBlendCount = m_pipe->blendCount;
                std::memcpy(m_bBlend, m_pipe->blend, m_pipe->blendCount * sizeof(DkBlendState));
                m_bAttribCount = m_pipe->attribCount; m_bBufferCount = m_pipe->bufferCount;
                std::memcpy(m_bAttribs, m_pipe->attribs, m_pipe->attribCount * sizeof(DkVtxAttribState));
                std::memcpy(m_bBuffers, m_pipe->buffers, m_pipe->bufferCount * sizeof(DkVtxBufferState));
            }
            m_pipeDirty = false;
            if (m_dyn) m_dynStencil.reset();  // a depth-stencil bind is not proven to keep masks/ref
            if (gp::PassInfo* pi = pass_info()) pi->pipes++;
            m_bindDirty = m_vbDirty = m_stencilDirty = true;
            // dkibkeep: Aurora binds the index buffer once per pass; a pipeline
            // change does not unbind it in deko3d. Keep only the exact buffer,
            // offset and format already bound in this pass.
            if ((m_g60mask & gpu60::kIbKeep) && m_ibBound && m_ib && m_ib == m_ibBoundBuf &&
                m_ibOffset == m_ibBoundOffset && m_ibFormat == m_ibBoundFormat) {
                m_ibDirty = false;
                m_g60.v[G60IbKept]++;
            } else {
                m_ibDirty = true;
            }
        }
        if (m_bindDirty) {
            bind_stage(m_pipe->vs, DkStage_Vertex);
            if (m_pipe->fs) bind_stage(m_pipe->fs, DkStage_Fragment);
            m_bindDirty = false;
        }
        if (m_vbDirty && m_pipe->bufferCount) {
            DkBufExtents ext[16];
            for (uint32_t i = 0; i < m_pipe->bufferCount; i++) {
                const VertexBinding& b = m_vb[i];
                if (b.buf) {
                    const uint64_t rest = b.buf->size > b.offset ? b.buf->size - b.offset : 0;
                    ext[i] = {g_stageActive ? stage_addr(b.buf, b.offset) : b.buf->block.gpu + b.offset,
                              uint32_t(std::min(b.size, rest))};
                    if (m_gp) gp_buf_read(b.buf, b.offset, b.offset + std::min(b.size, rest));
                } else {
                    ext[i] = {null_buffer(), kNullBufferSize};
                }
            }
            dkCmdBufBindVtxBuffers(R.cmd, 0, ext, m_pipe->bufferCount);
            m_vbDirty = false;
        }
        if (m_stencilDirty && m_pipe->stencil) {
            bool skip = false;
            if (m_dyn) {
                m_dynCounts[6]++;
                const uint32_t x[3] = {m_pipe->stencilWriteMask, m_stencilRef, m_pipe->stencilReadMask};
                skip = m_dynStencil.already(x);
                if (skip) m_dynCounts[7]++;
            }
            if (!skip)
                dkCmdBufSetStencil(R.cmd, DkFace_FrontAndBack, m_pipe->stencilWriteMask, m_stencilRef,
                                   m_pipe->stencilReadMask);
            m_stencilDirty = false;
        }
        return true;
    }

    const BindGroup::Entry* entry(uint32_t group, uint32_t binding) const {
        if (group >= 4 || !m_groups[group]) return nullptr;
        return m_groups[group]->find(binding);
    }

    // the stage's uniform buffers, storage buffers and texture/sampler pairs from the bound groups, by
    // the table its translation made (shader_translate.h)
    void bind_stage(const CompiledStage* cs, DkStage stage) {
        DkBufExtents ubo[16], ssbo[16];
        DkResHandle tex[32];
        uint32_t nUbo = 0, nSsbo = 0, nTex = 0;
        if (gp::PassInfo* pi = pass_info()) pi->binds++;
        for (const SlotBinding& b : cs->bindings) {
            const BindGroup::Entry* e = entry(b.group, b.binding);
            switch (b.kind) {
            case SlotBinding::Kind::Uniform:
            case SlotBinding::Kind::Storage: {
                DkBufExtents x = {null_buffer(), kNullBufferSize};
                if (e && e->buf) {
                    const uint64_t dyn = e->dynIndex >= 0 && e->dynIndex < 8 ? m_offsets[b.group][e->dynIndex] : 0;
                    x.addr = g_stageActive ? stage_addr(e->buf.get(), e->offset + dyn)
                                           : e->buf->block.gpu + e->offset + dyn;
                    x.size = uint32_t(e->size);
                    if (m_gp) {
                        gp_buf_read(e->buf.get(), e->offset + dyn, e->offset + dyn + e->size);
                        if (b.kind == SlotBinding::Kind::Storage)
                            gp_buf_write(e->buf.get(), e->offset + dyn, e->offset + dyn + e->size);
                    }
                }
                if (b.kind == SlotBinding::Kind::Uniform) {
                    x.size = std::min<uint32_t>(x.size, DK_UNIFORM_BUF_MAX_SIZE);
                    ubo[b.slot] = x;
                    nUbo = std::max<uint32_t>(nUbo, b.slot + 1);
                } else {
                    ssbo[b.slot] = x;
                    nSsbo = std::max<uint32_t>(nSsbo, b.slot + 1);
                }
                break;
            }
            case SlotBinding::Kind::Sampler: {
                View* v = e ? e->view.get() : nullptr;
                Samp* s = nullptr;
                if (b.samplerGroup != kNoSamplerGroup) {
                    const BindGroup::Entry* se = entry(b.samplerGroup, b.samplerBinding);
                    s = se ? se->samp.get() : nullptr;
                }
                tex[b.slot] = texture_handle(v, s);
                if (m_gp && v) gp_tex_read(v->tex.get());
                nTex = std::max<uint32_t>(nTex, b.slot + 1);
                break;
            }
            }
        }
        // (slots are dense per kind: every slot below the count has a binding)
        if ((m_g60mask & gpu60::kBindDedup) && m_render &&
            (stage == DkStage_Vertex || stage == DkStage_Fragment)) {
            // dkbinddedup: emit only slots whose exact bound words changed in
            // this pass (usually the one uniform offset). A slot the new
            // shader does not use is left bound, exactly as a dense rebind of
            // a shorter array leaves it.
            const int si = stage == DkStage_Vertex ? 0 : 1;
            for (uint32_t i = 0; i < nUbo; i++)
                if (m_uboCache[si].already(i, ubo[i].addr, ubo[i].size)) m_g60.v[G60BindSkipped]++;
                else dkCmdBufBindUniformBuffers(R.cmd, stage, i, &ubo[i], 1);
            for (uint32_t i = 0; i < nSsbo; i++)
                if (m_ssboCache[si].already(i, ssbo[i].addr, ssbo[i].size)) m_g60.v[G60BindSkipped]++;
                else dkCmdBufBindStorageBuffers(R.cmd, stage, i, &ssbo[i], 1);
            for (uint32_t i = 0; i < nTex; i++)
                if (m_texCache[si].already(i, uint64_t(tex[i]), 0)) m_g60.v[G60BindSkipped]++;
                else dkCmdBufBindTextures(R.cmd, stage, i, &tex[i], 1);
            return;
        }
        if (nUbo) dkCmdBufBindUniformBuffers(R.cmd, stage, 0, ubo, nUbo);
        if (nSsbo) dkCmdBufBindStorageBuffers(R.cmd, stage, 0, ssbo, nSsbo);
        if (nTex) dkCmdBufBindTextures(R.cmd, stage, 0, tex, nTex);
    }

    // diag texdump: count this draw or dispatch against every texture it samples, so the dump
    // at a present can pick the textures the game is actually using (the crowd's sprite sheets,
    // say) instead of guessing by size. Only runs while the switch is on.
    void note_sampled_textures() {
        if (!g_diag.texDump || !m_pipe) return;
        const CompiledStage* stages[3] = {m_pipe->vs, m_pipe->fs, m_pipe->cs};
        for (const CompiledStage* cs : stages) {
            if (!cs) continue;
            for (const SlotBinding& b : cs->bindings) {
                if (b.kind != SlotBinding::Kind::Sampler) continue;
                const BindGroup::Entry* e = entry(b.group, b.binding);
                if (e && e->view && e->view->tex) e->view->tex->sampledBinds++;
            }
        }
    }

    void dispatch(uint32_t x, uint32_t y, uint32_t z) {
        if (!m_computePass || !m_pipe || !m_pipe->compute || !m_pipe->valid) {
            SWDK_LOG_LIMITED(8, "replay: a dispatch without a usable compute pipeline is skipped");
            return;
        }
        if (m_pipeDirty) {
            const DkShader* shader = &m_pipe->cs->shader;
            dkCmdBufBindShaders(R.cmd, DkStageFlag_Compute, &shader, 1);
            m_pipeDirty = false;
            m_bindDirty = true;
        }
        if (m_bindDirty) {
            bind_stage(m_pipe->cs, DkStage_Compute);
            m_bindDirty = false;
        }
        dkCmdBufDispatchCompute(R.cmd, x, y, z);
        g_stats.dispatches++;
    }

    void copy(const CopyDesc& c) {
        copy_begin();
        g_stats.copies++;
        gp::Rec* const cr = gp::on() ? gp::rec() : nullptr;
        switch (c.kind) {
        case CopyDesc::BufferToBuffer: {
            if (!c.srcBuf || !c.dstBuf || c.size == 0) return;
            // dkdirectstage: copy_begin above already emitted the run's
            // barrier, so a skipped copy keeps both barriers. The [g60stage]
            // line is the engagement proof. While frame interpolation is
            // active the toggle stands down (fail-safe, gpu60_stage.h): the
            // real copy below runs and any live remap for the arena is erased.
            const bool stageToggle = g_diag.dkDirectStage.load(std::memory_order_relaxed);
            const bool stageOn =
                gpu60stage::direct_stage_enabled(stageToggle,
                                                 stageToggle ? aurora_get_frame_interpolation_fps() : 0);
            if (stageToggle && !stageOn) { g_stageTable.clear(); g_stageActive = false; }
            if (stageToggle || g_stageActive) {
                const int arena = gpu60stage::stage_copy_arena(
                    {c.srcBuf->label.c_str(), c.dstBuf->label.c_str(), c.srcBuf->size, c.dstBuf->size,
                     c.srcOffset, c.dstOffset, c.size, c.srcBuf->usage, c.dstBuf->usage});
                if (arena >= 0) {
                    if (stageToggle && !stageOn)
                        g_stageCounts.interpStanddowns.fetch_add(1, std::memory_order_relaxed);
                    if (g_stageTable.note_source(c.srcBuf)) {
                        g_stageSrcKeep = c.srcKeep;
                        if (stageOn) g_stageCounts.batches.fetch_add(1, std::memory_order_relaxed);
                    }
                    if (stageOn && g_stageSrcKeep && g_stageSrcKeep.get() == c.srcBuf) {
                        g_stageTable.set(arena, c.srcBuf, c.dstBuf, c.srcOffset);
                        g_stageActive = true;
                        g_stageCounts.skipped.fetch_add(1, std::memory_order_relaxed);
                        g_stageCounts.skippedBytes.fetch_add(c.size, std::memory_order_relaxed);
                        break;
                    }
                    if (stageOn) g_stageCounts.fallbacks.fetch_add(1, std::memory_order_relaxed);
                    g_stageTable.erase(arena);  // the real copy below is the truth
                    g_stageActive = g_stageTable.active();
                }
            }
            if (cr) {
                cr->copies[gp::CopB2B]++;
                gp_buf_read(c.srcBuf, c.srcOffset, c.srcOffset + c.size);
                gp_buf_write(c.dstBuf, c.dstOffset, c.dstOffset + c.size);
            }
            if (g_stageActive && (stage_remapped(c.srcBuf) || stage_remapped(c.dstBuf)))
                g_stageCounts.otherCopies.fetch_add(1, std::memory_order_relaxed);
            dkCmdBufCopyBuffer(R.cmd,
                               g_stageActive ? stage_addr(c.srcBuf, c.srcOffset, false)
                                             : c.srcBuf->block.gpu + c.srcOffset,
                               g_stageActive ? stage_addr(c.dstBuf, c.dstOffset, false)
                                             : c.dstBuf->block.gpu + c.dstOffset,
                               uint32_t(c.size));
            break;
        }
        case CopyDesc::BufferToTexture:
        case CopyDesc::TextureToBuffer: {
            const bool up = c.kind == CopyDesc::BufferToTexture;
            Buf* buf = up ? c.srcBuf : c.dstBuf;
            Tex* tex = up ? c.dstTex : c.srcTex;
            const uint32_t mip = up ? c.dstMip : c.srcMip;
            const WGPUOrigin3D& o = up ? c.dstOrigin : c.srcOrigin;
            if (!buf || !tex || !tex->valid || mip >= tex->mips) return;
            const uint32_t w = std::min(c.extent.width, tex->level_width(mip) - std::min(o.x, tex->level_width(mip)));
            const uint32_t h =
                std::min(c.extent.height, tex->level_height(mip) - std::min(o.y, tex->level_height(mip)));
            if (w == 0 || h == 0) return;
            const uint32_t rows = c.rowsPerImage ? c.rowsPerImage : (h + tex->fmt.blockH - 1) / tex->fmt.blockH;
            if (stage_remapped(buf)) g_stageCounts.otherCopies.fetch_add(1, std::memory_order_relaxed);
            const DkCopyBuf b = {g_stageActive ? stage_addr(buf, up ? c.srcOffset : c.dstOffset, false)
                                               : buf->block.gpu + (up ? c.srcOffset : c.dstOffset),
                                 c.bytesPerRow, c.bytesPerRow * rows};
            const DkImageView v = level_view(*tex, mip);
            const DkImageRect r = {o.x, o.y, o.z, w, h, std::max<uint32_t>(c.extent.depthOrArrayLayers, 1)};
            if (cr) {
                const uint64_t lo = up ? c.srcOffset : c.dstOffset;
                const uint64_t hi = lo + uint64_t(c.bytesPerRow) * rows * std::max<uint32_t>(c.extent.depthOrArrayLayers, 1);
                cr->copies[up ? gp::CopB2T : gp::CopT2B]++;
                if (up) {
                    gp_buf_read(buf, lo, hi);
                    gp_tex_write(tex);
                } else {
                    gp_tex_read(tex);
                    gp_buf_write(buf, lo, hi);
                }
            }
            if (!gf15_copy_refused(tex, !up)) {
                if (up) {
                    dkCmdBufCopyBufferToImage(R.cmd, &b, &v, &r, 0);
                } else {
                    dkCmdBufCopyImageToBuffer(R.cmd, &v, &r, &b, 0);
                }
            }
            break;
        }
        case CopyDesc::TextureToTexture: {
            Tex* s = c.srcTex;
            Tex* d = c.dstTex;
            if (!s || !d || !s->valid || !d->valid || c.srcMip >= s->mips || c.dstMip >= d->mips) return;
            uint32_t sx = c.srcOrigin.x, sy = c.srcOrigin.y, dx = c.dstOrigin.x, dy = c.dstOrigin.y;
            const uint32_t sw = s->level_width(c.srcMip), sh = s->level_height(c.srcMip);
            const uint32_t dw = d->level_width(c.dstMip), dh = d->level_height(c.dstMip);
            if (sx >= sw || sy >= sh || dx >= dw || dy >= dh) return;
            uint32_t w = std::min({c.extent.width, sw - sx, dw - dx});
            uint32_t h = std::min({c.extent.height, sh - sy, dh - dy});
            if (s->fmt.compressed) {
                // dkCmdBufCopyImage takes compressed rectangles in blocks (SwitchWakerHD)
                w = (w + s->fmt.blockW - 1) / s->fmt.blockW;
                h = (h + s->fmt.blockH - 1) / s->fmt.blockH;
                sx /= s->fmt.blockW;
                sy /= s->fmt.blockH;
                dx /= d->fmt.blockW;
                dy /= d->fmt.blockH;
            }
            const DkImageView sv = level_view(*s, c.srcMip), dv = level_view(*d, c.dstMip);
            const uint32_t layers = std::max<uint32_t>(c.extent.depthOrArrayLayers, 1);
            const DkImageRect sr = {sx, sy, c.srcOrigin.z, w, h, layers}, dr = {dx, dy, c.dstOrigin.z, w, h, layers};
            if (cr) {
                cr->copies[gp::CopT2T]++;
                gp_tex_read(s);
                gp_tex_write(d);
            }
            if (!gf15_copy_refused(s, true) && !gf15_copy_refused(d, false))
                dkCmdBufCopyImage(R.cmd, &sv, &sr, &dv, &dr, 0);
            break;
        }
        }
    }
};

DkIdxFormat index_format_of(WGPUIndexFormat f) {
    return f == WGPUIndexFormat_Uint32 ? DkIdxFormat_Uint32 : DkIdxFormat_Uint16;
}

void record_bind_group(Encoder* e, OpType type, uint32_t index, WGPUBindGroup group, size_t count,
                       const uint32_t* offsets) {
    if (!e) return;
    Op& op = e->add(type);
    op.index = uint8_t(index);
    op.obj = e->use(g_bindGroups.get(group));
    op.n = uint32_t(std::min<size_t>(count, 8));
    op.u[0] = uint32_t(e->words.size());
    for (uint32_t i = 0; i < op.n; i++) e->words.push_back(offsets[i]);
}

}  // namespace
}  // namespace swdk::wg

using namespace swdk;
using namespace swdk::wg;
namespace swdk { void gpu60_window_hook(uint64_t a, uint64_t b) { wg::gpu60_hook_impl(a, b); } }

namespace {

// Diagnostic readback (dk.h, picdump): copies the picture into a CPU-readable block, waits for
// the GPU, and logs what is actually in it: how many sampled pixels are lit, the brightest
// channel, each quadrant's average brightness, the centre pixel. Runs at a handful of present
// calls only; each one stalls the present for one GPU round trip. Under queue_mutex().
// diag bufdump: with the GPU idle, every live buffer's size, usage, label and how many of its first
// 4 MiB of 32-bit words are non-zero (staging should be full, and so should the vertex, uniform,
// index and storage buffers it is copied into; zeros there mean the copies never landed)
void buf_dump_maybe(uint64_t presentCall) {
    if (presentCall != 600 && presentCall != 1800 && presentCall != 3600) return;
    dkQueueWaitIdle(R.queue);
    dklog("bufdump at present %llu:", (unsigned long long)presentCall);
    g_buffers.for_each([](const Buf& b) {
        const uint64_t n = std::min<uint64_t>(b.size, 4u << 20) / 4;
        const uint32_t* w = reinterpret_cast<const uint32_t*>(b.block.cpu);
        uint64_t nonzero = 0, firstNonzero = UINT64_MAX;
        for (uint64_t i = 0; i < n; i++) {
            if (w[i]) {
                nonzero++;
                if (firstNonzero == UINT64_MAX) firstNonzero = i * 4;
            }
        }
        dklog("  buffer %s: %llu bytes, usage 0x%llX, last submit %llu, %llu of %llu words non-zero (first at %lld), "
              "words 0-3: %08X %08X %08X %08X",
              b.label.empty() ? "(no label)" : b.label.c_str(), (unsigned long long)b.size,
              (unsigned long long)b.usage, (unsigned long long)b.lastSerial.load(), (unsigned long long)nonzero,
              (unsigned long long)n, firstNonzero == UINT64_MAX ? -1ll : (long long)firstNonzero,
              n > 0 ? w[0] : 0, n > 1 ? w[1] : 0, n > 2 ? w[2] : 0, n > 3 ? w[3] : 0);
    });
    log_flush();
}

void pic_dump_maybe(const Tex& t, uint64_t presentCall) {
    if (presentCall != 90 && presentCall != 1500 && presentCall != 5400 && presentCall != 10800) return;
    if (t.fmt.compressed || t.fmt.depth || t.fmt.blockBytes != 4) {
        dklog("diag picdump @%llu: skipped, the picture format is not 4-byte pixels",
              (unsigned long long)presentCall);
        log_flush();
        return;
    }
    const uint32_t w = t.width, h = t.height, pitch = w * 4;
    static Block s_block;
    if (s_block && s_block.size < pitch * h) {
        block_destroy(s_block);
        s_block = Block{};
    }
    if (!s_block) s_block = block_create(pitch * h, "diag picdump");
    if (!s_block) {
        dklog("diag picdump: the readback block could not be created");
        return;
    }
    const DkImageView src = level_view(t, 0);
    const DkImageRect r = {0, 0, 0, w, h, 1};
    const DkCopyBuf b = {s_block.gpu, pitch, pitch * h};
    dkCmdBufCopyImageToBuffer(R.cmd, &src, &r, &b, 0);
    const uint64_t serial = recording_serial();
    flush();
    if (!wait_serial(serial)) {
        dklog("diag picdump: the GPU did not finish the copy in time");
        log_flush();
        return;
    }
    uint64_t lit = 0, samples = 0;
    uint32_t maxv = 0;
    uint64_t quadLum[4] = {0, 0, 0, 0}, quadN[4] = {0, 0, 0, 0};
    for (uint32_t y = 0; y < h; y += 8) {
        for (uint32_t x = 0; x < w; x += 8) {
            const uint8_t* p = s_block.cpu + uint64_t(y) * pitch + uint64_t(x) * 4;
            if (p[0] > 8 || p[1] > 8 || p[2] > 8) lit++;
            maxv = std::max({maxv, uint32_t(p[0]), uint32_t(p[1]), uint32_t(p[2])});
            const int q = (y >= h / 2 ? 2 : 0) + (x >= w / 2 ? 1 : 0);
            quadLum[q] += (uint32_t(p[0]) + p[1] + p[2]) / 3;
            quadN[q]++;
            samples++;
        }
    }
    const uint8_t* c = s_block.cpu + uint64_t(h / 2) * pitch + uint64_t(w / 2) * 4;
    dklog("diag picdump @%llu: %ux%u picture, %llu of %llu sampled pixels lit, brightest channel %u, quadrant "
          "brightness TL %llu TR %llu BL %llu BR %llu, centre pixel (%u,%u,%u,%u)",
          (unsigned long long)presentCall, w, h, (unsigned long long)lit, (unsigned long long)samples, maxv,
          (unsigned long long)(quadN[0] ? quadLum[0] / quadN[0] : 0),
          (unsigned long long)(quadN[1] ? quadLum[1] / quadN[1] : 0),
          (unsigned long long)(quadN[2] ? quadLum[2] / quadN[2] : 0),
          (unsigned long long)(quadN[3] ? quadLum[3] / quadN[3] : 0), c[0], c[1], c[2], c[3]);
    log_flush();
}

// diag texdump: at a few presents, the textures the game sampled most since the last dump
// (Tex::sampledBinds, counted in the replay while the switch is on) are copied out and saved
// under UserData/Logs: a .ppm for plain 4-byte pixel formats, which opens anywhere, and the
// raw bytes for anything else, with one manifest line per level in the log. Every mip level
// is dumped, not just level 0: level 0 checks out clean on all 18 textures captured,
// while the on-screen corruption hits small, distant sprites, which is exactly the content
// the GPU samples from the deeper levels. A saved level can then be compared with what the
// screen showed, which separates an upload that was already wrong (the corruption is in the
// file) from sampling that goes wrong (the file is clean). Under queue_mutex(); each level
// stalls for one GPU round trip, like picdump.
void tex_dump_maybe(uint64_t presentCall) {
    if (presentCall != 1800 && presentCall != 3600 && presentCall != 5400) return;
    uint32_t counts[1024];
    size_t nCounts = 0;
    g_textures.for_each([&](const Tex& t) {
        if (t.valid && !t.fmt.depth && t.sampledBinds && nCounts < 1024) counts[nCounts++] = t.sampledBinds;
    });
    if (!nCounts) {
        dklog("diag texdump @%llu: nothing was sampled since the last dump", (unsigned long long)presentCall);
        log_flush();
        return;
    }
    std::sort(counts, counts + nCounts, [](uint32_t a, uint32_t b) { return a > b; });
    const uint32_t threshold = counts[std::min<size_t>(nCounts, 6) - 1];
    dklog("diag texdump @%llu: %zu sampled textures, dumping the ones with at least %u sampled draws",
          (unsigned long long)presentCall, nCounts, threshold);
    static Block s_block;
    uint32_t dumped = 0;
    g_textures.for_each([&](const Tex& t) {
        if (dumped >= 6 || !t.valid || t.fmt.depth || t.sampledBinds < threshold) return;
        for (uint32_t level = 0; level < t.mips; level++) {
            const uint32_t w = t.level_width(level), h = t.level_height(level);
            const uint32_t pitch = (w + t.fmt.blockW - 1) / t.fmt.blockW * t.fmt.blockBytes;
            const uint32_t rows = (h + t.fmt.blockH - 1) / t.fmt.blockH;
            const uint32_t total = pitch * rows;
            if (!total || total > (16u << 20)) {
                dklog("  texdump: skipped mip %u of a %ux%u texture (format %u), %u bytes is too large to dump",
                      level, t.width, t.height, unsigned(t.wformat), total);
                continue;
            }
            if (s_block && s_block.size < total) {
                block_destroy(s_block);
                s_block = Block{};
            }
            if (!s_block) s_block = block_create(total, "diag texdump");
            if (!s_block) return;
            const DkImageView src = level_view(t, level);
            const DkImageRect r = {0, 0, 0, w, h, 1};
            const DkCopyBuf b = {s_block.gpu, pitch, total};
            dkCmdBufCopyImageToBuffer(R.cmd, &src, &r, &b, 0);
            const uint64_t serial = recording_serial();
            flush();
            if (!wait_serial(serial)) {
                dklog("  texdump: the GPU did not finish a copy in time");
                continue;
            }
            const bool pixels = !t.fmt.compressed && t.fmt.blockBytes == 4;
            char path[128];
            std::snprintf(path, sizeof(path), "/switch/spm-nx/UserData/Logs/texdump_p%llu_%u_%ux%u_f%u_m%u.%s",
                          (unsigned long long)presentCall, dumped, t.width, t.height, unsigned(t.wformat),
                          level, pixels ? "ppm" : "bin");
            FILE* f = std::fopen(path, "wb");
            if (!f) {
                dklog("  texdump: could not open %s", path);
                continue;
            }
            if (pixels) {
                std::fprintf(f, "P6\n%u %u\n255\n", w, h);
                std::vector<uint8_t> row(w * 3);
                for (uint32_t y = 0; y < h; y++) {
                    const uint8_t* srcRow = s_block.cpu + uint64_t(y) * pitch;
                    for (uint32_t x = 0; x < w; x++) {
                        row[x * 3 + 0] = srcRow[x * 4 + 0];
                        row[x * 3 + 1] = srcRow[x * 4 + 1];
                        row[x * 3 + 2] = srcRow[x * 4 + 2];
                    }
                    std::fwrite(row.data(), 1, row.size(), f);
                }
            } else {
                std::fwrite(s_block.cpu, 1, total, f);
            }
            std::fclose(f);
            if (pixels) {
                uint64_t bands[16] = {}, bandN[16] = {};
                for (uint32_t y = 0; y < h; y += 4) {
                    for (uint32_t x = 0; x < w; x += 4) {
                        const uint8_t* p = s_block.cpu + uint64_t(y) * pitch + uint64_t(x) * 4;
                        const uint32_t band = std::min<uint32_t>(x * 16 / w, 15);
                        bands[band] += (uint32_t(p[0]) + p[1] + p[2]) / 3;
                        bandN[band]++;
                    }
                }
                uint32_t avg[16];
                for (int i = 0; i < 16; i++) avg[i] = bandN[i] ? uint32_t(bands[i] / bandN[i]) : 0;
                dklog("  texdump %u mip %u/%u: %ux%u (level %ux%u) format %u, %u sampled draws, saved %s; "
                      "column brightness %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u",
                      dumped, level + 1, t.mips, t.width, t.height, w, h, unsigned(t.wformat), t.sampledBinds,
                      path, avg[0], avg[1], avg[2], avg[3], avg[4], avg[5], avg[6], avg[7], avg[8], avg[9],
                      avg[10], avg[11], avg[12], avg[13], avg[14], avg[15]);
            } else {
                uint64_t nonzero = 0;
                for (uint32_t i = 0; i < total; i++) nonzero += s_block.cpu[i] != 0;
                dklog("  texdump %u mip %u/%u: %ux%u (level %ux%u) format %u, %u sampled draws, saved %s; "
                      "%llu of %u bytes non-zero",
                      dumped, level + 1, t.mips, t.width, t.height, w, h, unsigned(t.wformat), t.sampledBinds,
                      path, (unsigned long long)nonzero, total);
            }
        }
        dumped++;
    });
    g_textures.for_each([](Tex& t) { t.sampledBinds = 0; });
    log_flush();
}
}  // namespace

extern "C" {

// ---- encoders
WGPUCommandEncoder __wrap_wgpuDeviceCreateCommandEncoder(WGPUDevice device, WGPUCommandEncoderDescriptor const* d) {
    WGPUCommandEncoder enc = __real_wgpuDeviceCreateCommandEncoder(device, d);
    if (enc && R.device) {
        auto e = std::make_shared<Encoder>();
        e->id = g_nextEncoderId.fetch_add(1, std::memory_order_relaxed);
        g_encoders.add(enc, std::move(e));
    }
    return enc;
}

void __wrap_wgpuCommandEncoderAddRef(WGPUCommandEncoder encoder) {
    g_encoders.add_ref(encoder);
    __real_wgpuCommandEncoderAddRef(encoder);
}

void __wrap_wgpuCommandEncoderRelease(WGPUCommandEncoder encoder) {
    g_encoders.release(encoder);
    __real_wgpuCommandEncoderRelease(encoder);
}

WGPURenderPassEncoder __wrap_wgpuCommandEncoderBeginRenderPass(WGPUCommandEncoder encoder,
                                                               WGPURenderPassDescriptor const* d) {
    WGPURenderPassEncoder pass = __real_wgpuCommandEncoderBeginRenderPass(encoder, d);
    auto e = g_encoders.get(encoder);
    if (!pass || !e || !d) return pass;
    PassDesc p;
    p.colorCount = uint32_t(std::min<size_t>(d->colorAttachmentCount, 8));
    for (uint32_t i = 0; i < p.colorCount; i++) {
        const WGPURenderPassColorAttachment& a = d->colorAttachments[i];
        p.color[i] = e->use(g_views.get(a.view));
        p.resolve[i] = e->use(g_views.get(a.resolveTarget));
        p.clear[i] = a.loadOp == WGPULoadOp_Clear;
        p.clearValue[i][0] = float(a.clearValue.r);
        p.clearValue[i][1] = float(a.clearValue.g);
        p.clearValue[i][2] = float(a.clearValue.b);
        p.clearValue[i][3] = float(a.clearValue.a);
    }
    if (const WGPURenderPassDepthStencilAttachment* ds = d->depthStencilAttachment) {
        p.depth = e->use(g_views.get(ds->view));
        p.clearDepth = ds->depthLoadOp == WGPULoadOp_Clear;
        p.depthValue = ds->depthClearValue;
        p.clearStencil = ds->stencilLoadOp == WGPULoadOp_Clear;
        p.stencilValue = uint8_t(ds->stencilClearValue);
    }
    Op& op = e->add(OpType::BeginRender);
    op.n = uint32_t(e->passes.size());
    e->passes.push_back(p);
    pass_add(pass, e);
    return pass;
}

WGPUComputePassEncoder __wrap_wgpuCommandEncoderBeginComputePass(WGPUCommandEncoder encoder,
                                                                 WGPUComputePassDescriptor const* d) {
    WGPUComputePassEncoder pass = __real_wgpuCommandEncoderBeginComputePass(encoder, d);
    auto e = g_encoders.get(encoder);
    if (!pass || !e) return pass;
    e->add(OpType::BeginCompute);
    pass_add(pass, e);
    return pass;
}

void __wrap_wgpuCommandEncoderCopyBufferToBuffer(WGPUCommandEncoder encoder, WGPUBuffer source,
                                                 uint64_t sourceOffset, WGPUBuffer destination,
                                                 uint64_t destinationOffset, uint64_t size) {
    auto e = g_encoders.get(encoder);
    if (!e) return;
    CopyDesc c;
    c.kind = CopyDesc::BufferToBuffer;
    c.srcKeep = g_buffers.get(source);
    c.srcBuf = e->use(c.srcKeep);
    c.dstBuf = e->use(g_buffers.get(destination));
    c.srcOffset = sourceOffset;
    c.dstOffset = destinationOffset;
    c.size = size;
    if (size == WGPU_WHOLE_SIZE && c.srcBuf) c.size = c.srcBuf->size > sourceOffset ? c.srcBuf->size - sourceOffset : 0;
    e->add(OpType::Copy).n = uint32_t(e->copies.size());
    e->copies.push_back(c);
}

void __wrap_wgpuCommandEncoderCopyBufferToTexture(WGPUCommandEncoder encoder, WGPUTexelCopyBufferInfo const* source,
                                                  WGPUTexelCopyTextureInfo const* destination,
                                                  WGPUExtent3D const* copySize) {
    auto e = g_encoders.get(encoder);
    if (!e || !source || !destination || !copySize) return;
    CopyDesc c;
    c.kind = CopyDesc::BufferToTexture;
    c.srcBuf = e->use(g_buffers.get(source->buffer));
    c.srcOffset = source->layout.offset;
    c.bytesPerRow = source->layout.bytesPerRow;
    c.rowsPerImage = source->layout.rowsPerImage == WGPU_COPY_STRIDE_UNDEFINED ? 0 : source->layout.rowsPerImage;
    c.dstTex = e->use(g_textures.get(destination->texture));
    c.dstMip = destination->mipLevel;
    c.dstOrigin = destination->origin;
    c.extent = *copySize;
    e->add(OpType::Copy).n = uint32_t(e->copies.size());
    e->copies.push_back(c);
}

void __wrap_wgpuCommandEncoderCopyTextureToBuffer(WGPUCommandEncoder encoder, WGPUTexelCopyTextureInfo const* source,
                                                  WGPUTexelCopyBufferInfo const* destination,
                                                  WGPUExtent3D const* copySize) {
    auto e = g_encoders.get(encoder);
    if (!e || !source || !destination || !copySize) return;
    CopyDesc c;
    c.kind = CopyDesc::TextureToBuffer;
    c.srcTex = e->use(g_textures.get(source->texture));
    c.srcMip = source->mipLevel;
    c.srcOrigin = source->origin;
    c.dstBuf = e->use(g_buffers.get(destination->buffer));
    c.dstOffset = destination->layout.offset;
    c.bytesPerRow = destination->layout.bytesPerRow;
    c.rowsPerImage =
        destination->layout.rowsPerImage == WGPU_COPY_STRIDE_UNDEFINED ? 0 : destination->layout.rowsPerImage;
    c.extent = *copySize;
    e->add(OpType::Copy).n = uint32_t(e->copies.size());
    e->copies.push_back(c);
}

void __wrap_wgpuCommandEncoderCopyTextureToTexture(WGPUCommandEncoder encoder,
                                                   WGPUTexelCopyTextureInfo const* source,
                                                   WGPUTexelCopyTextureInfo const* destination,
                                                   WGPUExtent3D const* copySize) {
    auto e = g_encoders.get(encoder);
    if (!e || !source || !destination || !copySize) return;
    CopyDesc c;
    c.kind = CopyDesc::TextureToTexture;
    c.srcTex = e->use(g_textures.get(source->texture));
    c.srcMip = source->mipLevel;
    c.srcOrigin = source->origin;
    c.dstTex = e->use(g_textures.get(destination->texture));
    c.dstMip = destination->mipLevel;
    c.dstOrigin = destination->origin;
    c.extent = *copySize;
    e->add(OpType::Copy).n = uint32_t(e->copies.size());
    e->copies.push_back(c);
}

WGPUCommandBuffer __wrap_wgpuCommandEncoderFinish(WGPUCommandEncoder encoder, WGPUCommandBufferDescriptor const* d) {
    WGPUCommandBuffer cb = __real_wgpuCommandEncoderFinish(encoder, d);
    auto e = g_encoders.get(encoder);
    if (cb && e) {
        e->finished = true;
        g_commandBuffers.add(cb, std::move(e));
    }
    return cb;
}

void __wrap_wgpuCommandBufferAddRef(WGPUCommandBuffer buffer) {
    g_commandBuffers.add_ref(buffer);
    __real_wgpuCommandBufferAddRef(buffer);
}

void __wrap_wgpuCommandBufferRelease(WGPUCommandBuffer buffer) {
    g_commandBuffers.release(buffer);
    __real_wgpuCommandBufferRelease(buffer);
}

// ---- render passes: recorded only (Dawn sees the begin and the end)
void __wrap_wgpuRenderPassEncoderSetPipeline(WGPURenderPassEncoder pass, WGPURenderPipeline pipeline) {
    Encoder* e = pass_encoder(pass);
    if (!e) return;
    e->add(OpType::SetRenderPipeline).obj = e->use(g_renderPipelines.get(pipeline));
}

void __wrap_wgpuRenderPassEncoderSetBindGroup(WGPURenderPassEncoder pass, uint32_t groupIndex, WGPUBindGroup group,
                                              size_t dynamicOffsetCount, uint32_t const* dynamicOffsets) {
    record_bind_group(pass_encoder(pass), OpType::SetBindGroup, groupIndex, group, dynamicOffsetCount, dynamicOffsets);
}

void __wrap_wgpuRenderPassEncoderSetVertexBuffer(WGPURenderPassEncoder pass, uint32_t slot, WGPUBuffer buffer,
                                                 uint64_t offset, uint64_t size) {
    Encoder* e = pass_encoder(pass);
    if (!e) return;
    Op& op = e->add(OpType::SetVertexBuffer);
    op.index = uint8_t(slot);
    op.obj = e->use(g_buffers.get(buffer));
    op.q[0] = offset;
    op.q[1] = size;
}

void __wrap_wgpuRenderPassEncoderSetIndexBuffer(WGPURenderPassEncoder pass, WGPUBuffer buffer, WGPUIndexFormat format,
                                                uint64_t offset, uint64_t size) {
    Encoder* e = pass_encoder(pass);
    if (!e) return;
    Op& op = e->add(OpType::SetIndexBuffer);
    op.index = uint8_t(index_format_of(format));
    op.obj = e->use(g_buffers.get(buffer));
    op.q[0] = offset;
    op.q[1] = size;
}

void __wrap_wgpuRenderPassEncoderSetViewport(WGPURenderPassEncoder pass, float x, float y, float width, float height,
                                             float minDepth, float maxDepth) {
    Encoder* e = pass_encoder(pass);
    if (!e) return;
    Op& op = e->add(OpType::SetViewport);
    op.f[0] = x;
    op.f[1] = y;
    op.f[2] = width;
    op.f[3] = height;
    op.f[4] = minDepth;
    op.f[5] = maxDepth;
}

void __wrap_wgpuRenderPassEncoderSetScissorRect(WGPURenderPassEncoder pass, uint32_t x, uint32_t y, uint32_t width,
                                                uint32_t height) {
    Encoder* e = pass_encoder(pass);
    if (!e) return;
    Op& op = e->add(OpType::SetScissor);
    op.u[0] = x;
    op.u[1] = y;
    op.u[2] = width;
    op.u[3] = height;
}

void __wrap_wgpuRenderPassEncoderSetBlendConstant(WGPURenderPassEncoder pass, WGPUColor const* color) {
    Encoder* e = pass_encoder(pass);
    if (!e || !color) return;
    Op& op = e->add(OpType::SetBlendConstant);
    op.f[0] = float(color->r);
    op.f[1] = float(color->g);
    op.f[2] = float(color->b);
    op.f[3] = float(color->a);
}

void __wrap_wgpuRenderPassEncoderSetStencilReference(WGPURenderPassEncoder pass, uint32_t reference) {
    Encoder* e = pass_encoder(pass);
    if (!e) return;
    e->add(OpType::SetStencilReference).u[0] = reference;
}

void __wrap_wgpuRenderPassEncoderDraw(WGPURenderPassEncoder pass, uint32_t vertexCount, uint32_t instanceCount,
                                      uint32_t firstVertex, uint32_t firstInstance) {
    Encoder* e = pass_encoder(pass);
    if (!e || vertexCount == 0 || instanceCount == 0) return;
    Op& op = e->add(OpType::Draw);
    op.u[0] = vertexCount;
    op.u[1] = instanceCount;
    op.u[2] = firstVertex;
    op.u[3] = firstInstance;
}

void __wrap_wgpuRenderPassEncoderDrawIndexed(WGPURenderPassEncoder pass, uint32_t indexCount, uint32_t instanceCount,
                                             uint32_t firstIndex, int32_t baseVertex, uint32_t firstInstance) {
    Encoder* e = pass_encoder(pass);
    if (!e || indexCount == 0 || instanceCount == 0) return;
    Op& op = e->add(OpType::DrawIndexed);
    op.u[0] = indexCount;
    op.u[1] = instanceCount;
    op.u[2] = firstIndex;
    op.u[3] = uint32_t(baseVertex);
    op.u[4] = firstInstance;
}

void __wrap_wgpuRenderPassEncoderEnd(WGPURenderPassEncoder pass) {
    if (Encoder* e = pass_encoder(pass)) {
        Op& op = e->add(OpType::EndRender);
        // the pass this end closes: the newest one begun
        op.n = e->passes.empty() ? 0 : uint32_t(e->passes.size() - 1);
    }
    __real_wgpuRenderPassEncoderEnd(pass);
}

void __wrap_wgpuRenderPassEncoderAddRef(WGPURenderPassEncoder pass) {
    pass_add_ref(pass);
    __real_wgpuRenderPassEncoderAddRef(pass);
}

void __wrap_wgpuRenderPassEncoderRelease(WGPURenderPassEncoder pass) {
    pass_release(pass);
    __real_wgpuRenderPassEncoderRelease(pass);
}

// ---- compute passes
void __wrap_wgpuComputePassEncoderSetPipeline(WGPUComputePassEncoder pass, WGPUComputePipeline pipeline) {
    Encoder* e = pass_encoder(pass);
    if (!e) return;
    e->add(OpType::SetComputePipeline).obj = e->use(g_computePipelines.get(pipeline));
}

void __wrap_wgpuComputePassEncoderSetBindGroup(WGPUComputePassEncoder pass, uint32_t groupIndex, WGPUBindGroup group,
                                               size_t dynamicOffsetCount, uint32_t const* dynamicOffsets) {
    record_bind_group(pass_encoder(pass), OpType::SetBindGroup, groupIndex, group, dynamicOffsetCount, dynamicOffsets);
}

void __wrap_wgpuComputePassEncoderDispatchWorkgroups(WGPUComputePassEncoder pass, uint32_t x, uint32_t y,
                                                     uint32_t z) {
    Encoder* e = pass_encoder(pass);
    if (!e || x == 0 || y == 0 || z == 0) return;
    Op& op = e->add(OpType::Dispatch);
    op.u[0] = x;
    op.u[1] = y;
    op.u[2] = z;
}

void __wrap_wgpuComputePassEncoderEnd(WGPUComputePassEncoder pass) {
    if (Encoder* e = pass_encoder(pass)) e->add(OpType::EndCompute);
    __real_wgpuComputePassEncoderEnd(pass);
}

void __wrap_wgpuComputePassEncoderAddRef(WGPUComputePassEncoder pass) {
    pass_add_ref(pass);
    __real_wgpuComputePassEncoderAddRef(pass);
}

void __wrap_wgpuComputePassEncoderRelease(WGPUComputePassEncoder pass) {
    pass_release(pass);
    __real_wgpuComputePassEncoderRelease(pass);
}

// ---- the queue
void __wrap_wgpuQueueSubmit(WGPUQueue queue, size_t commandCount, WGPUCommandBuffer const* commands) {
    std::vector<std::shared_ptr<Encoder>> encoders;
    encoders.reserve(commandCount);
    for (size_t i = 0; i < commandCount; i++) {
        if (auto e = g_commandBuffers.get(commands[i])) encoders.push_back(std::move(e));
    }
    if (!encoders.empty()) {
        const uint64_t l0 = now_ns();
        std::unique_lock<std::mutex> lock = lock_queue_timed();
        const uint64_t r0 = now_ns();
        g_cpu.lockWaitNs.fetch_add(r0 - l0, std::memory_order_relaxed);
        const uint64_t serial = recording_serial();
        for (auto& e : encoders) {
            if (e->submitted) continue;  // (Dawn refuses a second submit)
            e->submitted = true;
            Replay replay;
            replay.run(*e);
            std::vector<std::shared_ptr<void>> keep;
            keep.reserve(e->refs.size());
            for (auto& r : e->refs) {
                r->used_by(serial);
                keep.push_back(std::move(r));
            }
            e->refs.clear();
            keep_until_done(std::move(keep));
            // the op list is spent: its memory goes now, not with the command buffer
            std::vector<Op>().swap(e->ops);
            std::vector<CopyDesc>().swap(e->copies);
            std::vector<PassDesc>().swap(e->passes);
            std::vector<uint32_t>().swap(e->words);
        }
        stage_stamp_submit(serial);  // dkdirectstage: the staging slot this submit bound
        g_stats.submits++;
        flush();
        g_cpu.replayNs.fetch_add(now_ns() - r0, std::memory_order_relaxed);
        if (g_stats.submits == 1 || g_stats.submits % 3600 == 0) {
            dklog("replay: %llu submits, %llu passes, %llu draws (%llu skipped), %llu dispatches, %llu copies, "
                  "%llu queue writes (%llu KiB)",
                  (unsigned long long)g_stats.submits, (unsigned long long)g_stats.passes,
                  (unsigned long long)g_stats.draws, (unsigned long long)g_stats.skippedDraws,
                  (unsigned long long)g_stats.dispatches, (unsigned long long)g_stats.copies,
                  (unsigned long long)g_stats.writes, (unsigned long long)(g_stats.writeBytes >> 10));
        }
    }
    const uint64_t d0 = now_ns();
    __real_wgpuQueueSubmit(queue, commandCount, commands);
    g_cpu.dawnSubmitNs.fetch_add(now_ns() - d0, std::memory_order_relaxed);
}

// A queue write lands before every submit that follows it. When the GPU is done with the buffer and no
// recorded copy into it is pending, the CPU writes the memory itself; otherwise a copy from upload space.
void __wrap_wgpuQueueWriteBuffer(WGPUQueue queue, WGPUBuffer buffer, uint64_t bufferOffset, void const* data,
                                 size_t size) {
    (void)queue;
    auto b = g_buffers.get(buffer);
    if (!b || size == 0 || bufferOffset >= b->size) return;
    size = size_t(std::min<uint64_t>(size, b->size - bufferOffset));
    std::unique_lock<std::mutex> lock = lock_queue_timed();
    g_stats.writes++;
    g_stats.writeBytes += size;
    // dkdirectstage: no Aurora caller queue-writes a shared buffer today
    // (depth peek and the prepare screen own theirs), but a write must land
    // where the binds read, so a remapped destination redirects to its
    // staging arena and waits on that slot's serial, counted on [g60stage].
    if (const gpu60stage::RemapTable::Entry* se = g_stageActive ? g_stageTable.find(b.get()) : nullptr;
        se && g_stageSrcKeep) {
        bufferOffset += se->srcOffset;
        b = g_stageSrcKeep;
        g_stageCounts.queueWrites.fetch_add(1, std::memory_order_relaxed);
    }
    if (b->lastSerial.load(std::memory_order_acquire) <= completed_serial()) {
        memcpy(b->block.cpu + bufferOffset, data, size);
        if (gp::on())
            if (gp::Rec* r = gp::rec()) r->qwFast++;
        return;
    }
    copy_begin();
    if (gp::on())
        if (gp::Rec* r = gp::rec()) {
            r->qwUpload++;
            r->copies[gp::CopWriteBuf]++;
            gp_buf_write(b.get(), bufferOffset, bufferOffset + size);
        }
    const auto* src = static_cast<const uint8_t*>(data);
    constexpr size_t kPiece = 4u << 20;
    for (size_t at = 0; at < size; at += kPiece) {
        const size_t n = std::min(kPiece, size - at);
        const UploadAlloc u = upload_alloc(uint32_t(n), 16);
        memcpy(u.cpu, src + at, n);
        dkCmdBufCopyBuffer(R.cmd, u.gpu, b->block.gpu + bufferOffset + at, uint32_t(n));
    }
    b->used_by(recording_serial());
    keep_until_done(std::static_pointer_cast<void>(b));
}

void __wrap_wgpuQueueWriteTexture(WGPUQueue queue, WGPUTexelCopyTextureInfo const* destination, void const* data,
                                  size_t dataSize, WGPUTexelCopyBufferLayout const* dataLayout,
                                  WGPUExtent3D const* writeSize) {
    (void)queue;
    if (!destination || !dataLayout || !writeSize) return;
    auto t = g_textures.get(destination->texture);
    if (!t || !t->valid) return;
    const uint32_t mip = destination->mipLevel;
    if (mip >= t->mips) return;
    const FormatInfo& f = t->fmt;
    const WGPUOrigin3D& o = destination->origin;
    const uint32_t lw = t->level_width(mip), lh = t->level_height(mip);
    if (o.x >= lw || o.y >= lh) return;
    const uint32_t w = std::min(writeSize->width, lw - o.x), h = std::min(writeSize->height, lh - o.y);
    const uint32_t layers = std::max<uint32_t>(writeSize->depthOrArrayLayers, 1);
    if (w == 0 || h == 0) return;
    const uint32_t blocksW = (w + f.blockW - 1) / f.blockW, blocksH = (h + f.blockH - 1) / f.blockH;
    const uint32_t rowBytes = blocksW * f.blockBytes;
    const uint32_t srcPitch = dataLayout->bytesPerRow == WGPU_COPY_STRIDE_UNDEFINED ? rowBytes : dataLayout->bytesPerRow;
    const uint32_t srcRows =
        dataLayout->rowsPerImage == WGPU_COPY_STRIDE_UNDEFINED || dataLayout->rowsPerImage == 0 ? blocksH
                                                                                                 : dataLayout->rowsPerImage;
    const uint64_t need = dataLayout->offset + uint64_t(srcPitch) * srcRows * (layers - 1) +
                          uint64_t(srcPitch) * (blocksH - 1) + rowBytes;
    if (need > dataSize) {
        SWDK_LOG_LIMITED(8, "textures: a texture write of %zu bytes needs %llu: skipped", dataSize,
                         (unsigned long long)need);
        return;
    }
    // rows repacked at a 256-byte pitch in upload space
    const uint32_t pitch = align_up(rowBytes, 256);
    const uint64_t total = uint64_t(pitch) * blocksH * layers;
    if (total > 0xFFFF0000ull) return;
    std::unique_lock<std::mutex> lock = lock_queue_timed();
    g_stats.writes++;
    g_stats.writeBytes += total;
    const UploadAlloc u = upload_alloc(uint32_t(total), 256);
    const auto* src = static_cast<const uint8_t*>(data) + dataLayout->offset;
    for (uint32_t z = 0; z < layers; z++) {
        for (uint32_t y = 0; y < blocksH; y++) {
            memcpy(u.cpu + (uint64_t(z) * blocksH + y) * pitch, src + (uint64_t(z) * srcRows + y) * srcPitch, rowBytes);
        }
    }
    copy_begin();
    if (gp::on())
        if (gp::Rec* r = gp::rec()) {
            r->qwUpload++;
            r->copies[gp::CopWriteTex]++;
            gp_tex_write(t.get());
        }
    const DkCopyBuf b = {u.gpu, pitch, pitch * blocksH};
    const DkImageView v = level_view(*t, mip);
    const DkImageRect r = {o.x, o.y, o.z, w, h, layers};
    if (!gf15_copy_refused(t.get(), false)) dkCmdBufCopyBufferToImage(R.cmd, &b, &v, &r, 0);
    keep_until_done(std::static_pointer_cast<void>(t));
}

// ---- the present: Aurora's picture, scaled to fit, into a swapchain image
// The runtime's word on whether the frame being presented is gameplay (in a map, no
// Prepare sweep running), kept current on the game thread (spm_prepare_graphics.cpp).
bool spm_gameplay_present();

// ---- the CRT post filter (Options > Graphics > CRT filter / Vignette) --------------------------
// Copied from Brandon's JSRF NX port (src/nv2a_dk/nv2a_dk.c, the post pass of
// Build J as fixed by the postpass fix), where it is proven on this same
// deko3d present shape: when a step is on, the present's scaled blit of
// Aurora's finished picture is replaced by one fullscreen triangle strip
// sampling the picture, over the same dst rect the blit would fill. Both
// steps at 0 the blit is recorded exactly as before. The one structural
// difference from JSRF: Aurora's picture already has the settings menu and
// the FPS counter drawn into it (dk_aurora.h), so while the menu is open it
// is filtered along with the game; JSRF drew its menu after the pass. There
// is no later seam on this path: this present is the only one.
// The tables are the JSRF postpass-fix values verbatim (the diagnosis
// rebalance: luminance-neutral grille capped at 4%, brightness the scanline's
// own 1/(1-depth/2) compensation capped at 1.25, the saturation/contrast
// grade the first version lacked, vignette corners over a 0.90 radius at
// exponent 2.6 so the falloff lives in the corners). The scanline period is
// in presented pixels and scales with the swapchain's height (2 px at 720p,
// 3 px at 1080p): the raster belongs to the screen, not to the picture.
std::atomic<int> g_crtFilter{0};
std::atomic<int> g_crtVignette{0};

void aurora_switch_dk_set_crt_filter(int level) {
    g_crtFilter.store(level < 0 ? 0 : level > 4 ? 4 : level);
}
void aurora_switch_dk_set_crt_vignette(int level) {
    g_crtVignette.store(level < 0 ? 0 : level > 4 ? 4 : level);
}

namespace {

constexpr float kCrtTab[5][3] = {  // depth, grille, brightness
    {0.00f, 0.00f, 1.00f}, {0.15f, 0.01f, 1.08f}, {0.28f, 0.02f, 1.17f},
    {0.40f, 0.03f, 1.25f}, {0.55f, 0.04f, 1.25f},
};
constexpr float kCrtGradeTab[5][2] = {  // saturation, contrast, by CRT step
    {1.00f, 1.00f}, {1.05f, 1.02f}, {1.10f, 1.04f}, {1.18f, 1.07f}, {1.28f, 1.10f},
};
constexpr float kCrtVigTab[5] = {1.00f, 0.82f, 0.64f, 0.42f, 0.18f};
constexpr float kCrtVigExp = 2.6f;
constexpr float kCrtVigRad = 0.90f;

// JSRF's GLSL pair, transcribed to WGSL for this renderer's shader route
// (compile_stage: Tint, then uam -- the same compiler JSRF's pair met, one
// translation earlier). The vertex stage builds JSRF's CPU-filled strip in
// the shader from the vertex index instead: the same four corners in the
// same order, the same clip transform (y up, the picture's first row at +1),
// the same per-vertex framebuffer pixel. No vertex buffer, no attributes.
constexpr char kCrtWgsl[] = R"WGSL(
struct Post {
    dst: vec4<f32>,
    crt: vec4<f32>,
    vig: vec4<f32>,
    grade: vec4<f32>,
};
@group(0) @binding(0) var<uniform> post: Post;
@group(0) @binding(1) var picture: texture_2d<f32>;
@group(0) @binding(2) var picture_sampler: sampler;

struct VOut {
    @builtin(position) pos: vec4<f32>,
    @location(0) uv: vec2<f32>,
    @location(1) pix: vec2<f32>,
};

@vertex
fn vs_main(@builtin(vertex_index) i: u32) -> VOut {
    let cx = f32(i & 1u);
    let cy = f32((i >> 1u) & 1u);
    let px = post.dst.x + cx * post.dst.z;
    let py = post.dst.y + cy * post.dst.w;
    var o: VOut;
    o.uv = vec2<f32>(cx, cy);
    o.pix = vec2<f32>(px, py);
    o.pos = vec4<f32>(px * 2.0 / post.grade.z - 1.0, 1.0 - py * 2.0 / post.grade.w, 0.0, 1.0);
    return o;
}

@fragment
fn fs_main(in: VOut) -> @location(0) vec4<f32> {
    var c = textureSample(picture, picture_sampler, in.uv).rgb;
    let lp = in.pix - post.dst.xy;
    let scan = 1.0 - post.crt.y * step(1.0 - 1.0 / post.crt.x, fract(lp.y / post.crt.x));
    var grille = vec3<f32>(1.0 - post.crt.z);
    let gph = lp.x - 3.0 * floor(lp.x / 3.0);
    if (gph < 1.0) {
        grille.r = 1.0 + 2.0 * post.crt.z;
    } else if (gph < 2.0) {
        grille.g = 1.0 + 2.0 * post.crt.z;
    } else {
        grille.b = 1.0 + 2.0 * post.crt.z;
    }
    c = c * (scan * grille * post.crt.w);
    let lum = dot(c, vec3<f32>(0.299, 0.587, 0.114));
    c = mix(vec3<f32>(lum), c, post.grade.x);
    c = (c - 0.5) * post.grade.y + 0.5;
    let q = vec2<f32>((lp.x - 0.5 * post.dst.z) / (post.dst.z * post.vig.z),
                      (lp.y - 0.5 * post.dst.w) / (post.dst.w * post.vig.z));
    let r = clamp(length(q), 0.0, 1.0);
    c = c * (1.0 - (1.0 - post.vig.x) * pow(r, post.vig.y));
    return vec4<f32>(c, 1.0);
}
)WGSL";

int g_crtState = 0;  // 0 untried, 1 ready, -1 failed for the session (the blit stays)
const CompiledStage* g_crtVs = nullptr;
const CompiledStage* g_crtFs = nullptr;
uint32_t g_crtUboSlot = 0;   // the fragment stage's uniform slot, from its bindings
uint32_t g_crtTexSlot = 0;   // the fragment stage's texture slot, from its bindings
uint32_t g_crtVsUboSlot = 0; // the vertex stage's uniform slot, from its bindings
Block g_crtUniforms;         // a ring of UBO copies, one per in-flight present
uint32_t g_crtRing = 0;
uint32_t g_crtImageSlot = 0;  // the one image descriptor the pass owns
const DkImage* g_crtSrcImage = nullptr;  // the descriptor's current key (JSRF's four-part key:
void* g_crtSrcMem = nullptr;             // image, storage, width, height -- pooled pictures are
uint32_t g_crtSrcW = 0, g_crtSrcH = 0;   // recreated in place at a new shape)

bool crt_init() {
    if (g_crtState) return g_crtState > 0;
    g_crtState = -1;
    g_crtVs = compile_stage(kCrtWgsl, "vs_main", ShaderStage::Vertex);
    g_crtFs = compile_stage(kCrtWgsl, "fs_main", ShaderStage::Fragment);
    if (!g_crtVs || !g_crtFs) {
        dklog("crt: the post shader could not be built; the picture stays as shipped");
        return false;
    }
    bool haveUbo = false, haveTex = false;
    for (const SlotBinding& b : g_crtFs->bindings) {
        if (b.kind == SlotBinding::Kind::Uniform && !haveUbo) { g_crtUboSlot = b.slot; haveUbo = true; }
        if (b.kind == SlotBinding::Kind::Sampler && !haveTex) { g_crtTexSlot = b.slot; haveTex = true; }
    }
    bool haveVsUbo = false;
    for (const SlotBinding& b : g_crtVs->bindings) {
        if (b.kind == SlotBinding::Kind::Uniform && !haveVsUbo) { g_crtVsUboSlot = b.slot; haveVsUbo = true; }
    }
    if (!haveUbo || !haveTex || !haveVsUbo) {
        dklog("crt: the post shader's bindings are not the expected shape; the picture stays as shipped");
        return false;
    }
    g_crtUniforms = block_create(8 * 256, "crt post uniforms");
    if (!g_crtUniforms) return false;
    g_crtImageSlot = image_slot_alloc();
    if (!g_crtImageSlot) return false;
    g_crtState = 1;
    dklog("crt: post pass ready (Graphics: CRT filter / Vignette)");
    return true;
}

// Draw the picture into the swapchain image through the post pass, over the
// same dst rect the blit would fill. False -- and the caller records the
// blit instead -- when both steps are off or the pass could not be built.
bool crt_present(const Tex& t, const DkImageView& dst, uint32_t fx, uint32_t fy, uint32_t fw,
                 uint32_t fh, uint32_t dw, uint32_t dh) {
    const int crt = g_crtFilter.load(std::memory_order_relaxed);
    const int vig = g_crtVignette.load(std::memory_order_relaxed);
    if (!crt && !vig) return false;
    if (!crt_init()) return false;

    // The descriptor names the picture's image; rewritten only when the
    // picture moves (the cache key is all four parts, as in JSRF's fix).
    if (g_crtSrcImage != &t.image || g_crtSrcMem != t.mem.block || g_crtSrcW != t.width ||
        g_crtSrcH != t.height) {
        write_image_view_descriptor(g_crtImageSlot, level_view(t, 0));
        dkCmdBufBarrier(R.cmd, DkBarrier_None, DkInvalidateFlags_Descriptors);
        g_crtSrcImage = &t.image;
        g_crtSrcMem = t.mem.block;
        g_crtSrcW = t.width;
        g_crtSrcH = t.height;
    }

    float u[16] = {};
    u[0] = float(fx); u[1] = float(fy); u[2] = float(fw); u[3] = float(fh);
    u[4] = 2.0f * float(dh) / 720.0f;
    u[5] = kCrtTab[crt][0]; u[6] = kCrtTab[crt][1]; u[7] = kCrtTab[crt][2];
    u[8] = kCrtVigTab[vig]; u[9] = kCrtVigExp; u[10] = kCrtVigRad;
    u[12] = kCrtGradeTab[crt][0]; u[13] = kCrtGradeTab[crt][1];
    u[14] = float(dw); u[15] = float(dh);
    const uint32_t ring = (g_crtRing++) % 8;
    const DkGpuAddr uGpu = g_crtUniforms.gpu + ring * 256;
    dkCmdBufPushData(R.cmd, uGpu, u, sizeof u);

    const DkImageView* targets[1] = {&dst};
    dkCmdBufBindRenderTargets(R.cmd, targets, 1, nullptr);
    const DkViewport vp = {0.0f, 0.0f, float(dw), float(dh), 0.0f, 1.0f};
    dkCmdBufSetViewports(R.cmd, 0, &vp, 1);
    const DkScissor sc = {0, 0, dw, dh};
    dkCmdBufSetScissors(R.cmd, 0, &sc, 1);
    const DkShader* sh[2] = {&g_crtVs->shader, &g_crtFs->shader};
    dkCmdBufBindShaders(R.cmd, DkStageFlag_GraphicsMask, sh, 2);
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(R.cmd, &rs);
    DkColorState cs;
    dkColorStateDefaults(&cs);
    dkColorStateSetBlendEnable(&cs, 0, false);
    dkCmdBufBindColorState(R.cmd, &cs);
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    dkCmdBufBindColorWriteState(R.cmd, &cw);
    DkBlendState bs;
    dkBlendStateDefaults(&bs);
    dkCmdBufBindBlendStates(R.cmd, 0, &bs, 1);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = false;
    ds.depthWriteEnable = false;
    dkCmdBufBindDepthStencilState(R.cmd, &ds);
    const DkBufExtents ub = {uGpu, 256};
    // The block is bound at BOTH stages: the vertex stage builds the strip
    // from it (post.dst, and the framebuffer size in post.grade.zw). JSRF
    // filled its vertices on the CPU, so its block was fragment-only; here an
    // unbound vertex uniform reads zeros, dst/dw/dh collapse, and the strip
    // rasterizes nothing at all (the Nov 10 hardware proof: the draw covered
    // no pixel, and the diag magenta clear behind the picture showed through
    // untouched at every step of both ladders).
    dkCmdBufBindUniformBuffers(R.cmd, DkStage_Vertex, g_crtVsUboSlot, &ub, 1);
    dkCmdBufBindUniformBuffers(R.cmd, DkStage_Fragment, g_crtUboSlot, &ub, 1);
    const DkResHandle tex = dkMakeTextureHandle(g_crtImageSlot, kSamplerLinearClamp);
    dkCmdBufBindTextures(R.cmd, DkStage_Fragment, g_crtTexSlot, &tex, 1);
    dkCmdBufDraw(R.cmd, DkPrimitive_TriangleStrip, 4, 1, 0, 0);
    return true;
}

}  // namespace

bool aurora_switch_dk_present(void* texture) {
    auto t = g_textures.get(texture);
    if (!R.device || !t || !t->valid || !t->fmt.can2d) {
        SWDK_LOG_LIMITED(8, "present: the picture has no deko3d image: nothing shown");
        return false;
    }
    // Diag fps30, the 30 fps cap: while it is on, gameplay presents are shown one in
    // two, so each shown frame stays on the panel for a second vblank and the picture
    // updates at 30 Hz. The held call takes no swapchain image and waits for nothing:
    // Aurora's next picture simply replaces this one unseen, so the guest's own pace
    // never changes. Gameplay only (spm_gameplay_present): the Prepare sweep presents
    // through this same call, and the title card's hold counts presented frames, so
    // the sweep, the title, the logo and the loads all keep the panel's full rate.
    // While dstep is on this divider stands down entirely (the condition below): the
    // double-step mode owns the shown rate, and stacking a second divider on it would
    // hold rendered ticks the mode means to show.
    static bool s_fps30HoldNext = false;
    if (g_diag.fps30 && !g_diag.dstep && spm_gameplay_present()) {
        const bool hold = s_fps30HoldNext;
        s_fps30HoldNext = !s_fps30HoldNext;
        if (hold) return true;
    } else {
        s_fps30HoldNext = false;
    }
    // Diag gxskip, the GX-suppression spike: the runtime discards alternate gameplay
    // frames' GX output (gx_worker.h), and this divider — its own parity, independent of
    // fps30's — holds those frames' presents the same way, so the panel keeps the last
    // rendered picture instead of showing the sunk frame's empty one. The runtime starts
    // its alternation on a rendered frame and so does this parity; if a run ever shows a
    // black flicker instead, the two parities are a frame apart and this one's initial
    // value is the thing to flip. With both switches on, both dividers apply.
    static bool s_gxSkipHoldNext = false;
    if (g_diag.gxSkip && spm_gameplay_present()) {
        const bool hold = s_gxSkipHoldNext;
        s_gxSkipHoldNext = !s_gxSkipHoldNext;
        if (hold) return true;
    } else {
        s_gxSkipHoldNext = false;
    }
    // Diag dstep, the double-step mode: the runtime discards the first tick of each
    // gameplay pair (gx_worker.h), and this divider — its own parity, starting on a hold
    // because the runtime starts its pairs on a sunk tick — holds that tick's present the
    // same way, so the panel shows one picture per pair and it is always the rendered
    // tick's. fps30's divider stands down while dstep is on (its condition above), and
    // this one stands down while gxskip is on: the runtime yields the frames to the spike
    // then and the spike's divider holds them. As with the spike's divider, if a run ever
    // shows the empty picture instead, the two parities are a frame apart and this one's
    // initial value is the thing to flip.
    static bool s_dstepHoldNext = true;
    if (g_diag.dstep && !g_diag.gxSkip && spm_gameplay_present()) {
        const bool hold = s_dstepHoldNext;
        s_dstepHoldNext = !s_dstepHoldNext;
        if (hold) return true;
    } else {
        s_dstepHoldNext = true;
    }
    // (the wait for a free image, up to a vsync, outside the lock: the game's submits go on meanwhile)
    DkFence imageFence{};
    const uint64_t a0 = now_ns();
    const int slot = swapchain_acquire(&imageFence);
    const uint64_t acquireNs = now_ns() - a0;
    std::unique_lock<std::mutex> lock(queue_mutex());
    // gpupass: the present list's stamps bracket the GPU-side image wait, the Full barrier and the blit
    const bool gpOn = gp::on();
    if (gpOn) {
        gp::stamp(gp::PresentWait0);
        if (gp::Rec* r = gp::rec()) r->present = true;
    }
    swapchain_wait(&imageFence);
    if (gpOn) gp::stamp(gp::PresentWait1);
    const DkImage& target = swapchain_image(slot);
    DkImageView dst;
    dkImageViewDefaults(&dst, &target);
    // aspect fit
    const uint32_t sw = t->width, sh = t->height, dw = R.width, dh = R.height;
    uint32_t fw = dw, fh = uint32_t(uint64_t(dw) * sh / sw);
    if (fh > dh) {
        fh = dh;
        fw = uint32_t(uint64_t(dh) * sw / sh);
    }
    fw = std::max(fw, 1u);
    fh = std::max(fh, 1u);
    const uint32_t fx = (dw - fw) / 2, fy = (dh - fh) / 2;
    // the picture's draws done (whatever ran last)
    dkCmdBufBarrier(R.cmd, DkBarrier_Full, DkInvalidateFlags_Image);
    if (gpOn) {
        gp_barrier(gp::BarPresent);
        gp::stamp(gp::PresentBlit0);
    }
    static uint64_t s_presentCalls = 0;
    const uint64_t presentCall = ++s_presentCalls;
    if (g_diag.picDump) pic_dump_maybe(*t, presentCall);
    if (g_diag.magenta || fw != dw || fh != dh) {
        const DkImageView* targets[1] = {&dst};
        dkCmdBufBindRenderTargets(R.cmd, targets, 1, nullptr);
        const DkScissor s = {0, 0, dw, dh};
        dkCmdBufSetScissors(R.cmd, 0, &s, 1);
        // diag magenta: a clear colour the game never uses, so any of it left on screen after
        // the blit marks exactly the pixels the blit did not cover
        dkCmdBufClearColorFloat(R.cmd, 0, DkColorMask_RGBA, g_diag.magenta ? 1.0f : 0.0f, 0.0f,
                                g_diag.magenta ? 1.0f : 0.0f, 1.0f);
        dkCmdBufBarrier(R.cmd, DkBarrier_Fragments, 0);
        if (gpOn) gp_barrier(gp::BarPresentClear);
    }
    const DkImageView src = level_view(*t, 0);
    const DkImageRect sr = {0, 0, 0, sw, sh, 1};
    const DkImageRect dr = {fx, fy, 0, fw, fh, 1};
    // The CRT post filter replaces the blit while a step is on (crt_present
    // above); off, or if the pass could not be built, the blit stands.
    if (!crt_present(*t, dst, fx, fy, fw, fh, dw, dh)) {
        // 2D-engine reader witness: v1 compresses the EFB alone, so this
        // should read 0 unless the picture ever becomes the EFB itself.
        if (t->hwCompressed) g_gf15.blitColorSrc.fetch_add(1, std::memory_order_relaxed);
        dkCmdBufBlitImage(R.cmd, &src, &sr, &dst, &dr, DkBlitFlag_FilterLinear, 0);
    }
    if (gpOn) gp::stamp(gp::PresentBlit1);
    g_copyRun = true;  // the next draw into Aurora's picture waits for the blit
    g_gp.runFromPresent = true;
    keep_until_done(std::static_pointer_cast<void>(t));
    flush();
    if (g_diag.bufDump) buf_dump_maybe(presentCall);
    if (g_diag.texDump) tex_dump_maybe(presentCall);
    swapchain_present(slot);
    // frame pacing over the last 600 presents: the gaps between presents, the acquire waits and the
    // buffer maps' waits for the GPU (wgpu_objects.cpp)
    static uint64_t s_lastPresentNs = 0, s_gapMaxNs = 0, s_gapSlow = 0, s_acquireNs = 0, s_acquireMaxNs = 0;
    static uint64_t s_windowStartNs = 0, s_windowDraws = 0;
    static uint64_t s_hold1 = 0, s_hold2 = 0, s_hold3p = 0, s_lastBiasedBinds = 0;
    const uint64_t nowNs = now_ns();
    if (s_lastPresentNs) {
        const uint64_t gap = nowNs - s_lastPresentNs;
        s_gapMaxNs = std::max(s_gapMaxNs, gap);
        if (gap > 20'000'000) s_gapSlow++;  // a frame missed (60 Hz: 16.7 ms)
        // Inferred vblank holds (test build spec C1): each present gap quantised to the
        // nearest panel vblank. These are CPU-side present-to-present gaps stamped just after
        // the present is queued, not scanout truth: the histogram shows the 1/2/3 quantisation
        // and any systematic 3s in a clean-30 stretch, which is the pacing question being asked.
        const uint64_t holds = (gap + 8'333'333) / 16'666'667;
        if (holds <= 1) ++s_hold1;
        else if (holds == 2) ++s_hold2;
        else ++s_hold3p;
    }
    s_lastPresentNs = nowNs;
    s_acquireNs += acquireNs;
    s_acquireMaxNs = std::max(s_acquireMaxNs, acquireNs);
    if (!s_windowStartNs) s_windowStartNs = nowNs;
    if (R.presents % 600 == 0) {
        const MapWaitStats mw = map_wait_stats_take();
        // per present, over the window: the average gap, and the queue's CPU time
        const double perFrame = 600e6;
        const double windowMs = double(nowNs - s_windowStartNs) / 1e6;
        dklog("cpu per frame, presents %llu-%llu: %.1f ms between presents; replay %.2f ms, queue lock wait %.2f "
              "ms, Dawn submit %.2f ms; %llu draws",
              (unsigned long long)(R.presents - 599), (unsigned long long)R.presents, windowMs / 600.0,
              double(g_cpu.replayNs.exchange(0)) / perFrame, double(g_cpu.lockWaitNs.exchange(0)) / perFrame,
              double(g_cpu.dawnSubmitNs.exchange(0)) / perFrame,
              (unsigned long long)((g_stats.draws - s_windowDraws) / 600));
        s_windowDraws = g_stats.draws;
        s_windowStartNs = nowNs;
        dklog("pacing, presents %llu-%llu: %llu over 20 ms (longest %.1f ms); acquire %.1f ms avg, %.1f max; "
              "%llu map waits, %.1f ms total, %.1f max; vblank holds 1/2/3+ %llu/%llu/%llu; %llu biased binds",
              (unsigned long long)(R.presents - 599), (unsigned long long)R.presents, (unsigned long long)s_gapSlow,
              double(s_gapMaxNs) / 1e6, double(s_acquireNs) / 600e6, double(s_acquireMaxNs) / 1e6,
              (unsigned long long)mw.count, double(mw.totalNs) / 1e6, double(mw.maxNs) / 1e6,
              (unsigned long long)s_hold1, (unsigned long long)s_hold2, (unsigned long long)s_hold3p,
              (unsigned long long)(g_stats.biasedBinds - s_lastBiasedBinds));
        s_lastBiasedBinds = g_stats.biasedBinds;
        s_gapMaxNs = s_gapSlow = s_acquireNs = s_acquireMaxNs = 0;
        s_hold1 = s_hold2 = s_hold3p = 0;
    }
    if (R.presents == 1 || R.presents % 3600 == 0) {
        const MemoryStats m = memory_stats();
        const ShaderStats s = shader_stats();
        dklog("present %llu: %ux%u picture; images %llu MiB in %llu chunks, buffers %llu MiB in %llu blocks, %llu "
              "submits; shaders %llu from the cache file, %llu compiled (%.0f ms, longest %.0f ms), %llu failed; "
              "objects: %zu textures, %zu views, %zu buffers, %zu pipelines",
              (unsigned long long)R.presents, sw, sh, (unsigned long long)(m.imageBytes >> 20),
              (unsigned long long)m.imageChunks, (unsigned long long)(m.blockBytes >> 20),
              (unsigned long long)m.blocks, (unsigned long long)m.submits, (unsigned long long)s.fromFile,
              (unsigned long long)s.compiled, double(s.compileNs) / 1e6, double(s.compileMaxNs) / 1e6,
              (unsigned long long)s.failed, g_textures.size(), g_views.size(), g_buffers.size(),
              g_renderPipelines.size());
        log_flush();
    }
    // a dk_cmd.txt command, if one is waiting (device.cpp): looked for every 30th present, twice a
    // second, and outside the queue lock, because the look is a file open on the SD card
    lock.unlock();
    if (R.presents % 30 == 0) diag_cmd_poll();
    return true;
}

}  // extern "C"
