// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of
// the MPL was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
// Adapted from SwitchWaker (https://github.com/centollOS/SwitchWaker) at 92307ff: switch/deko/memory.cpp
// (the image heap, its tile-size fix, the code block, the fence locking), itself adapted from
// SwitchWakerHD's runtime/src/gfx/deko/memory.cpp. The frame rings became submission serials.
// deko3d memory and submissions (dk.h):
//   - serials: R.cmd records serial N; flush() signals a fence for it, submits and starts N + 1. The
//     fences sit in a ring of kFenceRing; a submit waits only if the ring is full of unfinished work;
//   - command memory and upload space come in chunks, each tagged with the last serial that used it
//     and reused once the GPU has passed that serial;
//   - objects the recorded commands use are kept alive (shared_ptr) until their serial is done;
//   - the image heap (64 MiB chunks, first fit), blocks of their own (buffers), the shader code block
//     and the descriptor block.
#include "spm_worker_blocked.h"
#include "dk.h"

#include "dk_aurora.h"

#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <utility>

namespace swdk {
namespace {

constexpr uint32_t kFenceRing = 32;
constexpr uint32_t kCmdChunkSize = 256u << 10;
constexpr uint32_t kUploadChunkSize = 4u << 20;
constexpr uint32_t kImageChunkSize = 64u << 20;

std::mutex g_queueMutex;

// deko3d aborts the process when a creation fails and never returns null: the line before names
// what was being created
DkMemBlock make_block(uint32_t size, uint32_t flags) {
    DkMemBlockMaker m;
    dkMemBlockMakerDefaults(&m, R.device, size);
    m.flags = flags;
    DkMemBlock b = dkMemBlockCreate(&m);
    return b;
}

DkMemBlock make_block_logged(uint32_t size, uint32_t flags, const char* what) {
    dklog("creating a memory block: %s, %u KiB (flags 0x%X)", what, size >> 10, flags);
    log_flush();
    DkMemBlock b = make_block(size, flags);
    dklog("memory block: %s at GPU address 0x%llX", what, (unsigned long long)dkMemBlockGetGpuAddr(b));
    return b;
}

// ---- serials and fences (fences under g_fenceMutex: the queue writes them at submit, other threads poll)
struct FenceSlot {
    DkFence fence{};
    uint64_t serial = 0;  // 0: never used
};
std::mutex g_fenceMutex;
FenceSlot g_fences[kFenceRing];
uint64_t g_recording = 1;            // under g_queueMutex
std::atomic<uint64_t> g_completed{0};
std::atomic<uint64_t> g_submitted{0};  // the newest serial submitted

void note_completed(uint64_t serial) {
    uint64_t c = g_completed.load(std::memory_order_relaxed);
    while (serial > c && !g_completed.compare_exchange_weak(c, serial, std::memory_order_acq_rel)) {
    }
}

uint64_t poll_completed() {
    std::lock_guard<std::mutex> lock(g_fenceMutex);
    uint64_t done = g_completed.load(std::memory_order_acquire);
    for (FenceSlot& f : g_fences) {
        if (f.serial > done && dkFenceWait(&f.fence, 0) == DkResult_Success) note_completed(f.serial);
    }
    return g_completed.load(std::memory_order_acquire);
}

// ---- chunks of command memory and upload space (under g_queueMutex)
struct Chunk {
    DkMemBlock block = nullptr;
    uint8_t* cpu = nullptr;
    DkGpuAddr gpu = 0;
    uint32_t size = 0;
    uint64_t lastSerial = 0;
};
struct ChunkPool {
    const char* what;
    uint32_t chunkSize;
    uint32_t flags;
    std::vector<Chunk> idle;  // lastSerial may still be in flight: checked when taken
    uint64_t created = 0;

    Chunk take(uint32_t minSize) {
        const uint64_t done = poll_completed();
        for (size_t i = 0; i < idle.size(); i++) {
            if (idle[i].lastSerial <= done && idle[i].size >= minSize) {
                Chunk c = idle[i];
                idle[i] = idle.back();
                idle.pop_back();
                return c;
            }
        }
        Chunk c;
        c.size = align_up(std::max(minSize, chunkSize), DK_MEMBLOCK_ALIGNMENT);
        c.block = make_block(c.size, flags);
        c.cpu = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(c.block));
        c.gpu = dkMemBlockGetGpuAddr(c.block);
        created++;
        if (created <= 4 || created % 16 == 0)
            dklog("%s: chunk %llu (%u KiB)", what, (unsigned long long)created, c.size >> 10);
        return c;
    }
    void give_back(Chunk c, uint64_t serial) {
        c.lastSerial = serial;
        idle.push_back(c);
    }
};
ChunkPool g_cmdPool{"command memory", kCmdChunkSize, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached};
ChunkPool g_uploadPool{"upload space", kUploadChunkSize, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached};
std::vector<Chunk> g_cmdInUse;  // fed to R.cmd during the recording serial
Chunk g_upload;                 // the current upload chunk
uint32_t g_uploadUsed = 0;

void add_cmd_memory(void*, DkCmdBuf cmd, size_t minReqSize) {
    Chunk c = g_cmdPool.take(uint32_t(minReqSize));
    dkCmdBufAddMemory(cmd, c.block, 0, c.size);
    g_cmdInUse.push_back(c);
}

// ---- objects kept until their serial is done (under g_queueMutex)
std::vector<std::shared_ptr<void>> g_keepNow;
std::deque<std::pair<uint64_t, std::vector<std::shared_ptr<void>>>> g_keepLater;

void release_done(uint64_t done) {
    while (!g_keepLater.empty() && g_keepLater.front().first <= done) {
        // destructors run here: they free image memory, blocks and descriptor slots, never take the queue lock
        g_keepLater.pop_front();
    }
}

// ---- image heap (g_heapMutex)
struct HeapChunk {
    DkMemBlock block;
    uint32_t size;
    std::vector<std::pair<uint32_t, uint32_t>> free;  // offset, size; sorted by offset
};
std::mutex g_heapMutex;
std::vector<HeapChunk> g_chunks;
MemoryStats g_stats;  // image/block figures under g_heapMutex

void add_chunk(uint32_t size) {
    char what[64];
    snprintf(what, sizeof what, "image heap chunk %zu", g_chunks.size());
    g_chunks.push_back(
        {make_block_logged(size, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image, what), size, {{0, size}}});
    g_stats.imageChunks = g_chunks.size();
}

void chunk_free(HeapChunk& c, uint32_t offset, uint32_t size) {
    auto it = std::lower_bound(c.free.begin(), c.free.end(), std::make_pair(offset, 0u));
    it = c.free.insert(it, {offset, size});
    if (it + 1 != c.free.end() && it->first + it->second == (it + 1)->first) {
        it->second += (it + 1)->second;
        c.free.erase(it + 1);
    }
    if (it != c.free.begin() && (it - 1)->first + (it - 1)->second == it->first) {
        (it - 1)->second += it->second;
        c.free.erase(it);
    }
}

DkMemBlock g_code = nullptr, g_descriptors = nullptr;
std::mutex g_codeMutex;
uint32_t g_codeUsed = 0;
std::atomic<bool> g_codeWritten{false};

}  // namespace

std::mutex& queue_mutex() { return g_queueMutex; }

void memory_init() {
    DkCmdBufMaker cm;
    dkCmdBufMakerDefaults(&cm, R.device);
    cm.cbAddMem = add_cmd_memory;
    dklog("creating the command buffer");
    log_flush();
    R.cmd = dkCmdBufCreate(&cm);
    g_code = make_block_logged(kCodeSize, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code,
                               "shader code");
    char what[96];
    snprintf(what, sizeof what, "descriptors (%u images, %u samplers)", kImageDescriptors, kSamplerDescriptors);
    g_descriptors = make_block_logged(align_up((kImageDescriptors + kSamplerDescriptors) * 32, DK_MEMBLOCK_ALIGNMENT),
                                      DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached, what);
    {
        std::lock_guard<std::mutex> lock(g_heapMutex);
        add_chunk(kImageChunkSize);  // the first image heap chunk now: its size shows in the set-up cost
    }
    std::lock_guard<std::mutex> lock(g_queueMutex);
    add_cmd_memory(nullptr, R.cmd, kCmdChunkSize);
    descriptors_bind();
}

// Aurora (aurora.cpp): the game thread's end_frame join on the frame worker, timed per window
extern "C" void aurora_take_end_frame_join(uint64_t* joins, uint64_t* totalNs, uint64_t* maxNs);
// gf15: the end_frame join timer was not imported with gpupass; the cpu line reads 0 joins.
extern "C" void aurora_take_end_frame_join(uint64_t* j, uint64_t* t, uint64_t* m) { *j = *t = *m = 0; }

// ---- gpupass core (dk.h namespace gp) ------------------------------------------------------------------
// Records live in a ring of kGpRing, one per command list while the switch is on; the stamp sink
// holds kMaxStamps 16-byte reports per ring slot (128 KiB). A record opens at its list's first
// command (flush() for the next serial, or lazily at the first stamp after the switch turns on)
// and closes at its flush, where the CPU submit time is taken. Completed records drain in flush()
// (the queue thread, under queue_mutex): the fence ring keeps at most 32 serials in flight, so the
// ring never holds an undrained record kGpRing lists old; a full ring drops (counted) instead of
// overwriting. The drain folds each record into the window totals of its scissornull state; the
// perftimer window hook prints and resets them.
namespace gp {
namespace {
constexpr uint32_t kGpRing = 64;
struct Report {
    uint64_t payload;    // +0: the report's payload word, never read
    uint64_t timestamp;  // +8: the GPU timestamp
};
static_assert(sizeof(Report) == 16 && offsetof(Report, timestamp) == 8, "deko3d counter reports are 16 bytes");
Block g_sink;
Rec g_ring[kGpRing];
uint64_t g_head = 0, g_tail = 0;  // records opened / drained (under g_queueMutex)
Rec* g_cur = nullptr;
uint64_t g_curSeq = 0;
uint64_t g_ringDrops = 0;
bool g_hookRegistered = false;
// the previous drained list, for the GPU idle between lists
uint64_t g_prevSerial = 0, g_prevEndTs = 0;
bool g_prevEndValid = false;

struct PassAcc {
    double ns = 0;
    uint64_t frames = 0, draws = 0, pipes = 0, binds = 0, sampled = 0, edgesAny = 0, edgesAdj = 0;
    uint32_t w = 0, h = 0, colors = 0, depth = 0;
};
struct Acc {
    uint64_t frameLists = 0, presentLists = 0, otherLists = 0, invalid = 0, overflow = 0;
    // frame lists
    double fSpan = 0, fHead = 0, fInPass = 0, fCopy = 0, fGapPass = 0, fGapCopy = 0, fTail = 0, fOther = 0;
    uint64_t passes = 0, copyRuns = 0, qwFast = 0, qwUpload = 0;
    uint64_t bars[BarCount] = {}, copies[CopCount] = {};
    uint64_t cenRaw[BarCount] = {}, cenOther[BarCount] = {}, cenNone[BarCount] = {}, cenB2B[BarCount] = {},
             cenEdge[BarCount] = {};
    uint64_t edgesAny = 0, edgesAdj = 0;
    PassAcc pass[kMaxPasses];
    // present lists
    double pSpan = 0, pHead = 0, pWait = 0, pBarrier = 0, pBlit = 0, pTail = 0;
    // GPU idle before a list (previous list's end to this list's start), by this list's kind
    double idleFrame = 0, idlePresent = 0, idleOther = 0;
    uint64_t idleFrameN = 0, idlePresentN = 0;
    // CPU submit to GPU list start, raw (GPU clock ns minus CPU clock ns: the offset between the two
    // clocks is unknown, so only differences and the window minimum mean anything)
    int64_t subFrameMin = INT64_MAX, subPresentMin = INT64_MAX;
    double subFrameSum = 0, subPresentSum = 0;
    uint64_t subFrameN = 0, subPresentN = 0;
    // flush() waiting for the fence ring (CPU)
    uint64_t fenceWaits = 0;
    double fenceWaitNs = 0;
};
std::mutex g_winMutex;
Acc g_acc[2];  // by scissornull state
uint64_t g_winRingDrops = 0;

Report* sink_at(uint64_t seq, uint32_t i) {
    return reinterpret_cast<Report*>(g_sink.cpu) + (seq % kGpRing) * kMaxStamps + i;
}

void window_hook(uint64_t firstFrame, uint64_t lastFrame);

Rec* open(bool hasStart) {
    if (g_cur) return g_cur;
    if (g_head - g_tail >= kGpRing) {
        g_ringDrops++;
        return nullptr;
    }
    if (!g_sink) {
        g_sink = block_create(kGpRing * kMaxStamps * sizeof(Report), "gpupass timestamp sink");
        std::memset(g_sink.cpu, 0, kGpRing * kMaxStamps * sizeof(Report));
    }
    if (!g_hookRegistered) {
        AuroraSetPerfWindowHook(&window_hook);
        g_hookRegistered = true;
        dklog("gpupass: armed (stamp sink %u KiB, %u records)", unsigned(kGpRing * kMaxStamps * sizeof(Report) >> 10),
              kGpRing);
    }
    g_curSeq = g_head++;
    Rec& r = g_ring[g_curSeq % kGpRing];
    r = Rec{};
    r.serial = g_recording;
    r.scissorNull = g_diag.scissorNull.load(std::memory_order_relaxed);
    r.magenta = g_diag.magenta.load(std::memory_order_relaxed);
    r.hasStart = hasStart;
    g_cur = &r;
    gp_census_list_start();
    return g_cur;
}

double ts_ns(uint64_t a, uint64_t b) { return b >= a ? double(dkTimestampToNs(b - a)) : 0.0; }

void fold(const Rec& r, uint64_t seq) {
    uint64_t ts[kMaxStamps];
    bool valid = !r.overflow && r.n > 0;
    for (uint32_t i = 0; i < r.n; i++) {
        ts[i] = sink_at(seq, i)->timestamp;
        if (ts[i] == 0 || (i && ts[i] < ts[i - 1])) valid = false;
    }
    const bool hasPass = r.nPasses > 0;
    std::lock_guard<std::mutex> lock(g_winMutex);
    Acc& a = g_acc[r.scissorNull ? 1 : 0];
    if (r.fenceWaitNs) {
        a.fenceWaits++;
        a.fenceWaitNs += double(r.fenceWaitNs);
    }
    if (!valid) {
        a.invalid++;
        if (r.overflow) a.overflow++;
        g_prevEndValid = false;
        return;
    }
    const bool startFirst = r.hasStart && r.kind[0] == ListStart;
    const bool endLast = r.kind[r.n - 1] == ListEnd;
    // GPU idle since the previous list, and CPU submit to GPU start
    if (startFirst && g_prevEndValid && g_prevSerial + 1 == r.serial) {
        const double idle = ts_ns(g_prevEndTs, ts[0]);
        if (hasPass) {
            a.idleFrame += idle;
            a.idleFrameN++;
        } else if (r.present) {
            a.idlePresent += idle;
            a.idlePresentN++;
        } else {
            a.idleOther += idle;
        }
    }
    if (startFirst && r.cpuSubmitNs) {
        const int64_t d = int64_t(dkTimestampToNs(ts[0])) - int64_t(r.cpuSubmitNs);
        if (hasPass) {
            a.subFrameMin = std::min(a.subFrameMin, d);
            a.subFrameSum += double(d);
            a.subFrameN++;
        } else if (r.present) {
            a.subPresentMin = std::min(a.subPresentMin, d);
            a.subPresentSum += double(d);
            a.subPresentN++;
        }
    }
    g_prevSerial = r.serial;
    g_prevEndValid = endLast;
    g_prevEndTs = endLast ? ts[r.n - 1] : 0;
    const double span = ts_ns(ts[0], ts[r.n - 1]);
    if (hasPass) {
        a.frameLists++;
        a.fSpan += span;
        for (uint32_t i = 1; i < r.n; i++) {
            const Kind p = Kind(r.kind[i - 1]), k = Kind(r.kind[i]);
            const double d = ts_ns(ts[i - 1], ts[i]);
            if (p == ListStart) a.fHead += d;
            else if (p == PassBegin && k == PassEnd) {
                a.fInPass += d;
                if (r.ord[i] < kMaxPasses) a.pass[r.ord[i]].ns += d;
            } else if (p == CopyBegin) a.fCopy += d;  // to its CopyEnd, or to the list end
            else if (p == PassEnd && k == ListEnd) a.fTail += d;
            else if (p == CopyEnd && k == ListEnd) a.fTail += d;
            else if (p == PassEnd) a.fGapPass += d;
            else if (p == CopyEnd) a.fGapCopy += d;
            else a.fOther += d;
        }
        a.passes += r.nPasses;
        a.copyRuns += r.copyRuns;
        a.qwFast += r.qwFast;
        a.qwUpload += r.qwUpload;
        a.edgesAny += r.edgesAny;
        a.edgesAdj += r.edgesAdj;
        for (uint32_t b = 0; b < BarCount; b++) {
            a.bars[b] += r.bars[b];
            a.cenRaw[b] += r.cenRaw[b];
            a.cenOther[b] += r.cenOther[b];
            a.cenNone[b] += r.cenNone[b];
            a.cenB2B[b] += r.cenB2B[b];
            a.cenEdge[b] += r.cenEdge[b];
        }
        for (uint32_t c = 0; c < CopCount; c++) a.copies[c] += r.copies[c];
        for (uint32_t p = 0; p < r.nPasses && p < kMaxPasses; p++) {
            PassAcc& pa = a.pass[p];
            const PassInfo& pi = r.pass[p];
            pa.frames++;
            pa.draws += pi.draws;
            pa.pipes += pi.pipes;
            pa.binds += pi.binds;
            pa.sampled += pi.sampled;
            pa.edgesAny += pi.edgesAny;
            pa.edgesAdj += pi.edgesAdj;
            pa.w = pi.w;
            pa.h = pi.h;
            pa.colors = pi.colors;
            pa.depth = pi.depth;
        }
    } else if (r.present) {
        a.presentLists++;
        a.pSpan += span;
        for (uint32_t b = 0; b < BarCount; b++) a.bars[b] += r.bars[b];
        for (uint32_t i = 1; i < r.n; i++) {
            const Kind p = Kind(r.kind[i - 1]), k = Kind(r.kind[i]);
            const double d = ts_ns(ts[i - 1], ts[i]);
            if (k == PresentWait0) a.pHead += d;
            else if (p == PresentWait0) a.pWait += d;
            else if (p == PresentWait1) a.pBarrier += d;
            else if (p == PresentBlit0) a.pBlit += d;
            else a.pTail += d;
        }
    } else {
        a.otherLists++;
        a.qwFast += r.qwFast;
        a.qwUpload += r.qwUpload;
        for (uint32_t b = 0; b < BarCount; b++) a.bars[b] += r.bars[b];
    }
}

void drain() {
    const uint64_t done = poll_completed();
    while (g_tail < g_head) {
        Rec& r = g_ring[g_tail % kGpRing];
        if (&r == g_cur || r.serial > done) break;
        fold(r, g_tail);
        g_tail++;
    }
}

const char* kBarName[BarCount] = {"pass-end", "copy-in", "copy-out", "present-tail", "present", "present-clear",
                                  "compute"};

void print_acc(const Acc& a, int sn, uint64_t firstFrame, uint64_t lastFrame, uint64_t ringDrops,
               uint64_t joinN, double joinMs, double joinMaxMs) {
    const double f = a.frameLists ? double(a.frameLists) : 1.0;
    const double ms = 1e-6 / f;
    std::fprintf(stderr,
                 "[gpupass] frames %llu-%llu scissornull=%d: lists frame %llu present %llu other %llu, invalid %llu "
                 "(overflow %llu), ring drops %llu, magenta=%d\n",
                 (unsigned long long)firstFrame, (unsigned long long)lastFrame, sn, (unsigned long long)a.frameLists,
                 (unsigned long long)a.presentLists, (unsigned long long)a.otherLists, (unsigned long long)a.invalid,
                 (unsigned long long)a.overflow, (unsigned long long)ringDrops,
                 g_diag.magenta.load(std::memory_order_relaxed) ? 1 : 0);
    if (!a.frameLists) return;
    std::fprintf(stderr,
                 "[gpupass]   frame list ms/f: span %.3f = head %.3f + in-pass %.3f + copy %.3f + gap after pass %.3f "
                 "+ gap after copy %.3f + tail %.3f (+ other %.3f); passes/f %.2f, copy runs/f %.2f\n",
                 a.fSpan * ms, a.fHead * ms, a.fInPass * ms, a.fCopy * ms, a.fGapPass * ms, a.fGapCopy * ms,
                 a.fTail * ms, a.fOther * ms, double(a.passes) / f, double(a.copyRuns) / f);
    std::fprintf(stderr,
                 "[gpupass]   copies/f: write-buf %.2f write-tex %.2f b2b %.2f b2t %.2f t2b %.2f t2t %.2f resolve %.2f; "
                 "queue writes/f: memcpy fast path %.2f, upload copy %.2f\n",
                 double(a.copies[CopWriteBuf]) / f, double(a.copies[CopWriteTex]) / f, double(a.copies[CopB2B]) / f,
                 double(a.copies[CopB2T]) / f, double(a.copies[CopT2B]) / f, double(a.copies[CopT2T]) / f,
                 double(a.copies[CopResolve]) / f, double(a.qwFast) / f, double(a.qwUpload) / f);
    char buf[640];
    int at = 0;
    for (uint32_t b = 0; b < BarCount; b++)
        at += std::snprintf(buf + at, sizeof buf - at, "%s%s %.2f", b ? ", " : "", kBarName[b], double(a.bars[b]) / f);
    std::fprintf(stderr, "[gpupass]   drains/f: %s\n", buf);
    at = 0;
    for (uint32_t b = 0; b < BarCount; b++) {
        if (!a.bars[b]) continue;
        at += std::snprintf(buf + at, sizeof buf - at, "%s%s %.2f/%.2f/%.2f/%.2f/%.2f", at ? ", " : "", kBarName[b],
                            double(a.cenRaw[b]) / f, double(a.cenOther[b]) / f, double(a.cenNone[b]) / f,
                            double(a.cenB2B[b]) / f, double(a.cenEdge[b]) / f);
    }
    std::fprintf(stderr,
                 "[gpupass]   census/f (needed RAW / needed WAW-WAR / unneeded / back-to-back / list edge): %s; "
                 "pass-to-pass sampling edges/f: any %.2f, adjacent %.2f\n",
                 buf, double(a.edgesAny) / f, double(a.edgesAdj) / f);
    const double pf = a.presentLists ? 1e-6 / double(a.presentLists) : 0.0;
    std::fprintf(stderr,
                 "[gpupass]   present list ms/present: span %.3f = head %.3f + image wait %.3f + barrier %.3f + blit "
                 "%.3f + tail %.3f; gpu idle ms/f before frame list %.3f, before present list %.3f, before other "
                 "%.3f\n",
                 a.pSpan * pf, a.pHead * pf, a.pWait * pf, a.pBarrier * pf, a.pBlit * pf, a.pTail * pf,
                 a.idleFrame * ms, a.idlePresent * ms, a.idleOther * ms);
    std::fprintf(stderr,
                 "[gpupass]   cpu: fence-ring waits %llu (%.3f ms/f); frame-worker join %.3f ms/f (max %.2f ms, %llu "
                 "joins, window-wide); submit->gpu start raw us (clock offset unknown) frame min %.1f mean %.1f, "
                 "present min %.1f mean %.1f\n",
                 (unsigned long long)a.fenceWaits, a.fenceWaitNs * ms, joinMs, joinMaxMs, (unsigned long long)joinN,
                 a.subFrameN ? double(a.subFrameMin) / 1e3 : 0.0,
                 a.subFrameN ? a.subFrameSum / double(a.subFrameN) / 1e3 : 0.0,
                 a.subPresentN ? double(a.subPresentMin) / 1e3 : 0.0,
                 a.subPresentN ? a.subPresentSum / double(a.subPresentN) / 1e3 : 0.0);
    // the top 8 pass ordinals by GPU time
    uint32_t order[kMaxPasses];
    uint32_t n = 0;
    for (uint32_t p = 0; p < kMaxPasses; p++)
        if (a.pass[p].frames) order[n++] = p;
    std::sort(order, order + n, [&](uint32_t x, uint32_t y) { return a.pass[x].ns > a.pass[y].ns; });
    for (uint32_t i = 0; i < n && i < 8; i++) {
        const PassAcc& p = a.pass[order[i]];
        const double pfr = double(p.frames);
        std::fprintf(stderr,
                     "[gpupass]   pass #%u: %.3f ms/f, draws/f %.1f, pipeline binds/f %.1f, stage binds/f %.1f, target "
                     "%ux%u (%u color%s), sampled textures/f %.1f, pass-written of those %.2f (adjacent %.2f), in "
                     "%llu of %llu frames\n",
                     order[i], p.ns * ms, double(p.draws) / pfr, double(p.pipes) / pfr, double(p.binds) / pfr, p.w,
                     p.h, p.colors, p.depth ? " + depth" : "", double(p.sampled) / pfr, double(p.edgesAny) / pfr,
                     double(p.edgesAdj) / pfr, (unsigned long long)p.frames, (unsigned long long)a.frameLists);
    }
}

void window_hook(uint64_t firstFrame, uint64_t lastFrame) {
    uint64_t joinN = 0, joinNs = 0, joinMaxNs = 0;
    aurora_take_end_frame_join(&joinN, &joinNs, &joinMaxNs);
    if (!on()) {
        std::lock_guard<std::mutex> lock(g_winMutex);
        g_acc[0] = Acc{};
        g_acc[1] = Acc{};
        return;
    }
    Acc acc[2];
    uint64_t drops;
    {
        std::lock_guard<std::mutex> lock(g_winMutex);
        acc[0] = g_acc[0];
        acc[1] = g_acc[1];
        g_acc[0] = Acc{};
        g_acc[1] = Acc{};
        drops = g_winRingDrops;
        g_winRingDrops = 0;
    }
    const double frames = double(lastFrame >= firstFrame ? lastFrame - firstFrame + 1 : 1);
    for (int sn = 0; sn < 2; sn++) {
        const Acc& a = acc[sn];
        if (!a.frameLists && !a.presentLists && !a.otherLists && !a.invalid) continue;
        print_acc(a, sn, firstFrame, lastFrame, drops, joinN, double(joinNs) / 1e6 / frames,
                  double(joinMaxNs) / 1e6);
    }
    log_flush();
}
}  // namespace

bool on() { return g_diag.gpuPass.load(std::memory_order_relaxed); }

Rec* rec() {
    if (!on()) return nullptr;
    return g_cur ? g_cur : open(false);
}

void stamp(Kind k, uint8_t ord) {
    Rec* r = rec();
    if (!r) return;
    if (r->n >= kMaxStamps) {
        r->overflow = true;
        return;
    }
    Report* rep = sink_at(g_curSeq, r->n);
    rep->timestamp = 0;
    dkCmdBufReportCounter(R.cmd, DkCounter_Timestamp,
                          g_sink.gpu + ((g_curSeq % kGpRing) * kMaxStamps + r->n) * sizeof(Report));
    r->kind[r->n] = k;
    r->ord[r->n] = ord;
    r->n++;
}

// flush() hooks (under g_queueMutex)
void flush_end(uint64_t fenceWaitNs) {
    if (!g_cur) {
        if (!on()) return;
        open(false);
        if (!g_cur) return;
    }
    if (on()) {
        g_cur->fenceWaitNs = fenceWaitNs;
        gp_census_list_end(g_cur);
        stamp(ListEnd);
    } else {
        g_cur->overflow = true;  // the switch went off mid-list: the record is incomplete
    }
}
void flush_submitted() {
    if (g_cur) g_cur->cpuSubmitNs = now_ns();
    g_cur = nullptr;
}
void flush_next_list() {
    {
        std::lock_guard<std::mutex> lock(g_winMutex);
        g_winRingDrops += g_ringDrops;
        g_ringDrops = 0;
    }
    if (on() && open(true)) stamp(ListStart);
    drain();
}
}  // namespace gp

uint64_t recording_serial() { return g_recording; }

void flush() {
    check_queue("a submit");
    const uint64_t serial = g_recording;
    FenceSlot& slot = g_fences[serial % kFenceRing];
    uint64_t fenceWaitNs = 0;
    if (slot.serial != 0 && slot.serial > g_completed.load(std::memory_order_acquire)) {
        // the ring is full of unfinished work: the oldest submit has to finish first
        const uint64_t w0 = now_ns();
        SpmWorkerBlockedScope blocked(kSpmBlockedGpuFence);
        DkFence copy;
        {
            std::lock_guard<std::mutex> lock(g_fenceMutex);
            copy = slot.fence;
        }
        if (dkFenceWait(&copy, 10'000'000'000ll) != DkResult_Success)
            dklog("submit %llu: the GPU has not finished submit %llu after 10 s", (unsigned long long)serial,
                  (unsigned long long)slot.serial);
        note_completed(slot.serial);
        fenceWaitNs = now_ns() - w0;
    }
    gp::flush_end(fenceWaitNs);  // gpupass: the list's end stamp, before its fence
    dkCmdBufSignalFence(R.cmd, &slot.fence, true);
    const DkCmdList list = dkCmdBufFinishList(R.cmd);
    {
        std::lock_guard<std::mutex> lock(g_fenceMutex);
        dkQueueSubmitCommands(R.queue, list);
        slot.serial = serial;
    }
    dkQueueFlush(R.queue);
    gp::flush_submitted();
    g_submitted.store(serial, std::memory_order_release);
    g_stats.submits++;
    for (const Chunk& c : g_cmdInUse) g_cmdPool.give_back(c, serial);
    g_cmdInUse.clear();
    if (g_upload.block) g_upload.lastSerial = serial;
    if (!g_keepNow.empty()) {
        g_keepLater.emplace_back(serial, std::move(g_keepNow));
        g_keepNow = {};
    }
    g_recording = serial + 1;
    // dkCmdBufClear rewinds to the start of the memory fed last (deko3d 0.5.0 keeps it), which the
    // submitted list still uses: feed a fresh chunk explicitly (as deko_examples' CCmdMemRing)
    dkCmdBufClear(R.cmd);
    add_cmd_memory(nullptr, R.cmd, kCmdChunkSize);
    gp::flush_next_list();  // gpupass: the next list's start stamp; drains finished records
    release_done(poll_completed());
    descriptors_reclaim();
    descriptors_bind();
}

uint64_t completed_serial() { return poll_completed(); }

bool wait_serial(uint64_t serial) {
    if (serial == 0 || serial <= g_completed.load(std::memory_order_acquire)) return true;
    if (serial > g_submitted.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(g_queueMutex);
        if (serial >= g_recording) flush();
    }
    for (int waited = 0; waited < 5; waited++) {
        if (poll_completed() >= serial) return true;
        DkFence copy;
        uint64_t slotSerial;
        {
            std::lock_guard<std::mutex> lock(g_fenceMutex);
            const FenceSlot& slot = g_fences[serial % kFenceRing];
            copy = slot.fence;
            slotSerial = slot.serial;
        }
        if (slotSerial != serial) return true;  // overwritten: only after it was finished
        SpmWorkerBlockedScope blocked(kSpmBlockedGpuFence);
        if (dkFenceWait(&copy, 2'000'000'000ll) == DkResult_Success) {
            note_completed(serial);
            return true;
        }
        dklog("waiting for submit %llu: not finished after %d s%s", (unsigned long long)serial, (waited + 1) * 2,
              dkQueueIsInErrorState(R.queue) ? "; the queue is in an error state" : "");
    }
    return false;
}

void keep_until_done(std::shared_ptr<void> obj) {
    if (obj) g_keepNow.push_back(std::move(obj));
}

void keep_until_done(std::vector<std::shared_ptr<void>>&& objs) {
    if (g_keepNow.empty()) {
        g_keepNow = std::move(objs);
        return;
    }
    g_keepNow.insert(g_keepNow.end(), std::make_move_iterator(objs.begin()), std::make_move_iterator(objs.end()));
    objs.clear();
}

UploadAlloc upload_alloc(uint32_t size, uint32_t alignment) {
    alignment = std::max<uint32_t>(alignment, 16);
    uint32_t at = align_up(g_uploadUsed, alignment);
    if (!g_upload.block || at + size > g_upload.size) {
        if (g_upload.block) g_uploadPool.give_back(g_upload, g_recording);
        g_upload = g_uploadPool.take(size);
        g_uploadUsed = 0;
        at = 0;
    }
    g_upload.lastSerial = g_recording;
    g_uploadUsed = at + size;
    return {g_upload.cpu + at, g_upload.gpu + at};
}

void image_tile_size_fix(DkImageLayoutMaker& m, uint32_t rows) {
    if (m.flags & (DkImageFlags_PitchLinear | DkImageFlags_CustomTileSize | DkImageFlags_UsageVideo)) return;
    if (m.type == DkImageType_1D || m.type == DkImageType_1DArray || m.type == DkImageType_3D ||
        m.type == DkImageType_Buffer)
        return;  // (3D images: deko3d's depth tile never shrinks at level 0)
    if (m.type == DkImageType_2DMS || m.type == DkImageType_2DMSArray) {
        if (m.msMode == DkMsMode_4x || m.msMode == DkMsMode_8x) rows *= 2;  // the multisampled height
    }
    // deko3d's choice (dkImageLayoutInitialize: pickTileSize of 1.5 x the height in GOBs) ...
    const uint32_t gobs = (rows + rows / 2 + 7) / 8;
    const uint32_t tile = gobs >= 16 ? 4 : gobs >= 8 ? 3 : gobs >= 4 ? 2 : gobs >= 2 ? 1 : 0;
    // ... and its level-0 shrink (calcLevelOffset: adjustTileSize(m_tileH, 8, height))
    uint32_t shrunk = tile;
    while (shrunk && (8u << (shrunk - 1)) >= rows) shrunk--;
    if (shrunk == tile) return;  // deko3d's own layout is consistent
    m.flags |= DkImageFlags_CustomTileSize;
    m.tileSize = DkTileSize(shrunk);
}

ImageAlloc image_alloc(uint32_t size, uint32_t alignment) {
    size = align_up(size, 256);
    alignment = std::max<uint32_t>(alignment, 256);
    std::lock_guard<std::mutex> lock(g_heapMutex);
    for (int pass = 0; pass < 2; pass++) {
        for (size_t ci = 0; ci < g_chunks.size(); ci++) {
            HeapChunk& c = g_chunks[ci];
            for (size_t i = 0; i < c.free.size(); i++) {
                auto [off, len] = c.free[i];
                const uint32_t at = align_up(off, alignment);
                if (at - off + size > len) continue;
                c.free.erase(c.free.begin() + long(i));
                if (at > off) chunk_free(c, off, at - off);
                if (at + size < off + len) chunk_free(c, at + size, off + len - at - size);
                g_stats.imageBytes += size;
                return {c.block, at, size, int(ci)};
            }
        }
        add_chunk(std::max(kImageChunkSize, align_up(size + alignment, DK_MEMBLOCK_ALIGNMENT)));
    }
    fatal("image heap: cannot place %u bytes", size);
}

void image_free(const ImageAlloc& a) {
    if (a.chunk < 0) return;
    std::lock_guard<std::mutex> lock(g_heapMutex);
    chunk_free(g_chunks[size_t(a.chunk)], a.offset, a.size);
    g_stats.imageBytes -= a.size;
}

Block block_create(uint32_t size, const char* what) {
    size = align_up(std::max<uint32_t>(size, 1), DK_MEMBLOCK_ALIGNMENT);
    Block b;
    (void)what;
    b.block = make_block(size, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    b.cpu = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(b.block));
    b.gpu = dkMemBlockGetGpuAddr(b.block);
    b.size = size;
    std::lock_guard<std::mutex> lock(g_heapMutex);
    g_stats.blockBytes += size;
    g_stats.blocks++;
    return b;
}

void block_destroy(Block& b) {
    if (!b.block) return;
    dkMemBlockDestroy(b.block);
    {
        std::lock_guard<std::mutex> lock(g_heapMutex);
        g_stats.blockBytes -= b.size;
        g_stats.blocks--;
    }
    b = Block{};
}

bool code_take_written() { return g_codeWritten.exchange(false, std::memory_order_acq_rel); }

bool code_load(DkShader& shader, const void* dksh, uint32_t size, const char* name) {
    std::lock_guard<std::mutex> lock(g_codeMutex);
    const uint32_t at = align_up(g_codeUsed, DK_SHADER_CODE_ALIGNMENT);
    if (at + size > kCodeSize - DK_SHADER_CODE_UNUSABLE_SIZE) {
        static int logged = 0;
        if (logged++ < 10) dklog("shader code memory full: %s (%u bytes) not loaded", name, size);
        return false;
    }
    uint8_t* const dst = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(g_code)) + at;
    memcpy(dst, dksh, size);
    DkShaderMaker m;
    dkShaderMakerDefaults(&m, g_code, at);
    dkShaderInitialize(&shader, &m);
    if (!dkShaderIsValid(&shader)) {
        dklog("shader %s (%u bytes of DKSH) is not valid", name, size);
        return false;
    }
    g_codeUsed = at + size;
    g_codeWritten.store(true, std::memory_order_release);
    return true;
}

uint32_t code_used() {
    std::lock_guard<std::mutex> lock(g_codeMutex);
    return g_codeUsed;
}

DkGpuAddr image_descriptors() { return dkMemBlockGetGpuAddr(g_descriptors); }
DkGpuAddr sampler_descriptors() { return dkMemBlockGetGpuAddr(g_descriptors) + kImageDescriptors * 32; }

MemoryStats memory_stats() {
    MemoryStats s;
    {
        std::lock_guard<std::mutex> lock(g_heapMutex);
        s = g_stats;
    }
    s.uploadChunks = g_uploadPool.created;
    s.cmdChunks = g_cmdPool.created;
    return s;
}

}  // namespace swdk
