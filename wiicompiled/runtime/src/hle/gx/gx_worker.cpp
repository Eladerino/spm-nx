// The GX worker's record ring (gx_worker.h): storage, replay and the mode switch.
//
// One ring, owned by the game thread. Records are packed back to back, each a 16-byte header (the
// replay function and the payload size) followed by its payload, every record starting on a 16-byte
// boundary. Drain replays them oldest first and empties the ring; nothing is ever replayed twice or
// out of order.
//
// Threaded mode (stage 3): the game thread still writes every record, and the worker thread (core
// 2) replays them. The game thread publishes what it has written in batches (Publish); the worker
// replays up to the published end and reports how far it got. A record is only ever touched by one
// thread at a time: the game thread writes and extends records past the published end, the worker
// reads records before it. The ends are monotonic counters and the ring wraps (frame overlap,
// phase 1): a record never straddles the wrap, Reserve pads the tail with a no-op record instead,
// and Drain no longer rewinds anything, it only waits for the worker to reach the published end.
// Every exchange goes through one mutex,
// a few dozen times a frame, so each thread's writes are visible to the other when it takes over.

#include "gx_worker.h"
#include "spm_zfreezelazy.h"

#include <dolphin/gx/GXAurora.h>  // AuroraGxSetSink: the gxskip spike's Aurora-side sink

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(__SWITCH__)
// libnx's svc wrappers (switch/kernel/svc.h), declared here so this file need not include <switch.h>
// (its global Thread and Mutex types collide with the runtime's in a unity build).
extern "C" uint32_t svcSetThreadCoreMask(uint32_t handle, int32_t coreId, uint32_t affinityMask);
extern "C" uint32_t threadGetCurHandle(void);  // libnx (switch.h is not included here)
extern "C" void svcSleepThread(int64_t nanoseconds);
// Horizon's address arbiter (libnx svc.h), the futex the gxfutex hand-off sleeps on.
extern "C" uint32_t svcWaitForAddress(void* address, uint32_t arbType, int64_t value, int64_t timeout);
extern "C" uint32_t svcSignalToAddress(void* address, uint32_t signalType, int32_t value, int32_t count);
extern "C" uint32_t svcGetInfo(uint64_t* out, uint32_t id0, uint32_t handle, uint64_t id1);
#endif

#if defined(__SWITCH__)
#include "spm_worker_blocked.h"
#endif
extern "C" uint64_t spm_vi_retrace_total();  // vi.cpp

namespace GxWorker {

std::atomic<uint8_t> g_engaged{0};
thread_local bool t_selfDeferArmed = false;

// ---- the gxskip spike (gx_worker.h) -----------------------------------------------------------
// The switch itself arrives through spm_gxskip_set (device.cpp's diag_init / diag_set), the
// same extern "C" hook pattern as the pose and rtt logs. Everything else here is owner-thread
// state, written at presented-frame boundaries in GxSkipPresentedFrame.
std::atomic<bool> g_gxSkipRequested{false};
bool g_frameSunk = false;   // the frame being produced has its GX output discarded
bool g_skipNext = false;    // parity: the next gameplay frame is the sunk one
bool g_haveBoundary = false;
std::chrono::steady_clock::time_point g_lastBoundary{};
// Present-to-present intervals of ended frames, by bucket, for the [gxskip] window line. The
// owner writes; the perftimer's printing thread reads and keeps what it last printed (the Stat
// pattern below, with microseconds in place of a plain count).
struct SkipBucket {
    std::atomic<uint64_t> frames{0};
    std::atomic<uint64_t> micros{0};
    uint64_t printedFrames = 0;
    uint64_t printedMicros = 0;
    void Add(uint64_t us) noexcept {
        frames.store(frames.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        micros.store(micros.load(std::memory_order_relaxed) + us, std::memory_order_relaxed);
    }
    // {frames, mean ms} since the last call.
    std::pair<uint64_t, double> TakeDelta() noexcept {
        const uint64_t f = frames.load(std::memory_order_relaxed);
        const uint64_t us = micros.load(std::memory_order_relaxed);
        const uint64_t df = f - printedFrames;
        const uint64_t dus = us - printedMicros;
        printedFrames = f;
        printedMicros = us;
        return {df, df != 0 ? static_cast<double>(dus) / 1000.0 / static_cast<double>(df) : 0.0};
    }
};
SkipBucket g_sunkBucket;
SkipBucket g_renderedBucket;

// ---- the dstep mode (gx_worker.h) -------------------------------------------------------------
// The switch arrives through spm_dstep_set, the same hook pattern as gxskip's. The rest is
// owner-thread state written at presented-frame boundaries in DstepPresentedFrame: while the
// mode owns the frames, presented frames pair up as (sunk tick, rendered tick) and only the
// rendered tick is shown.
std::atomic<bool> g_dstepRequested{false};
bool g_dstepEngaged = false;     // the mode owned the frame now being produced
bool g_dstepSunkNext = true;     // pair parity: the next produced frame is the pair's sunk tick
bool g_dstepCurValid = false;    // the frame that just ended was produced under the mode
bool g_dstepCurSunk = false;     // ... and was its pair's sunk tick
bool g_dstepHaveBoundary = false;
std::chrono::steady_clock::time_point g_dstepLastBoundary{};
uint64_t g_dstepPairSunkMicros = 0;  // the open pair's sunk tick, waiting for its rendered tick
SkipBucket g_dstepSunkBucket;
SkipBucket g_dstepRenderedBucket;
SkipBucket g_dstepShownBucket;  // one entry per completed pair: the pair's whole interval
// The engaged span the [dstep] rate divides by: the same intervals the two tick buckets
// take, accumulated in microseconds at the moment each is closed, so ticks, shown frames
// and span always describe the same owned ticks. It grows only while the mode owns the
// frames — a disengagement (switch off, gate shut, yield to the spike) closes the span
// where it stands, and the next engagement's ticks start a fresh span from their own
// first boundary — and PrintDstepWindow takes its per-window delta like the buckets do.
struct SpanMicros {
    std::atomic<uint64_t> micros{0};
    uint64_t printed = 0;
    void Add(uint64_t us) noexcept {
        micros.store(micros.load(std::memory_order_relaxed) + us, std::memory_order_relaxed);
    }
    uint64_t TakeDelta() noexcept {
        const uint64_t now = micros.load(std::memory_order_relaxed);
        const uint64_t delta = now - printed;
        printed = now;
        return delta;
    }
};
SpanMicros g_dstepSpan;

// ---- the dflushcoal experiment (gx_worker.h) ---------------------------------------------------
// The switch itself arrives through spm_dflushcoal_set (device.cpp's diag_init / diag_set),
// the same extern "C" hook pattern as the spike's. The witness it reads is owner-thread
// state down with the ring's other totals (NoteDcFlushDrained / DcFlushRedundant there).
std::atomic<bool> g_dflushCoalRequested{false};

// ---- the dcnosync experiment (gx_worker.h) -----------------------------------------------------
// The switch arrives through spm_dcnosync_set, the same hook pattern; os_cache.cpp's DcRangeOp
// reads it once per data-cache op and reports what it did through NoteDcNoSync.
std::atomic<bool> g_dcNoSyncRequested{false};

// ---- the invtexq experiment (gx_worker.h, Kind::QueueIfAsked) ----------------------------------
// The switch arrives through spm_invtexq_set; the dispatch layer reads it on every such call.
std::atomic<bool> g_queueIfAskedRequested{false};

// ---- the kpadnosync experiment (gx_worker.h, Kind::NoSyncIfAsked) -----------------------------
std::atomic<bool> g_noSyncIfAskedRequested{false};

// ---- the natnosync experiment (gx_worker.h, NativeSyncPoint) ----------------------------------
std::atomic<bool> g_natNoSyncRequested{false};  // Switch: on by default through diag_init
// This file's own __FILE__ must classify as GX layer, or the classification the registration
// macros rely on is broken in this build tree and the switch must stay inert.
constexpr bool kNatNoSyncClassifies = IsGxLayerFile(__FILE__);

// gxspin (on by default; dk_diag gxspin=0 turns it off): the caught-up worker polls briefly
// before sleeping (WorkerMain). Forwarded through spm_gxspin_set.
std::atomic<bool> g_gxSpinRequested{true};
// gxfutex (off by default; dk_diag gxfutex=1): the caught-up worker sleeps on Horizon's address
// arbiter (Worker::wakeSeq) instead of workCv, so Publish's wake cannot be lost. Switch only;
// elsewhere the switch changes nothing. Forwarded through spm_gxfutex_set.
std::atomic<bool> g_gxFutexRequested{false};
// gxsvclate (off by default; dk_diag gxsvclate=1): a drain waiting on the worker runs the guest
// timing service (VI, alarms, audio) only once it has waited kServiceAfter, instead of after
// every 1 ms timeout. Retraces are 16.7 ms apart, so a few milliseconds late is still on time,
// and the owner spends the wait watching for the worker instead. Forwarded through
// spm_gxsvclate_set.
std::atomic<bool> g_gxSvcLateRequested{false};
constexpr auto kServiceAfter = std::chrono::milliseconds(4);

namespace {

constexpr size_t kRingBytes = size_t{2} << 20;  // 2 MiB: a heavy frame's worth is about 1 MiB
constexpr size_t kAlign = 16;

struct RecordHeader {
    ReplayFn replay;
    uint32_t size;  // payload bytes
    uint32_t reserved;
};
static_assert(sizeof(RecordHeader) == kAlign, "a record's payload starts one alignment unit in");

alignas(kAlign) uint8_t g_ring[kRingBytes];
uint64_t g_write = 0;      // end of the last record's payload, a counter that never rewinds: its
                           // ring offset is the counter modulo kRingBytes (phase 1, above)
uint64_t g_lastRecord = 0; // counter of the newest record's header; valid while g_hasLastRecord
bool g_hasLastRecord = false;
uint64_t g_drainMark = 0;  // the counter the last completed drain replayed up to
// Frame overlap phase 2 (gx_worker.h): the write counter just past the newest frame's copy
// record, and the previous frame's, which is as far as a frame boundary drains. Owner thread
// only, like g_write: GXCopyDisp notes the newest at its record's Commit, the boundary
// adopts it as the previous after draining.
uint64_t g_newestFrameMark = 0;
uint64_t g_prevFrameMark = 0;
bool g_reserved = false;         // between Reserve and Commit
bool g_draining = false;
// sealdefer (gx_worker.h): the pending seal, game thread only
bool g_sealPending = false;
uint64_t g_sealMark = 0;
void (*g_sealFn)() = nullptr;
std::chrono::steady_clock::time_point g_sealArmedAt{};
// Written only by the owner at a frame boundary; read by the perftimer's printing thread too.
std::atomic<uint8_t> g_mode{static_cast<uint8_t>(Mode::Off)};
std::atomic<uint8_t> g_requestedMode{static_cast<uint8_t>(Mode::Off)};
thread_local bool t_owner = false;
bool g_hasOwner = false;
thread_local bool t_worker = false;
void (*g_waitService)() = nullptr;

// Threaded mode: the hand-off to the worker thread. Heap-allocated and never freed, so nothing
// destroys a joinable thread at exit (libnx runs static destructors before its own exit hooks).
constexpr size_t kPublishBytes = 32u << 10;  // the game thread hands over at least this much at once
constexpr uint32_t kProgressBytes = 32u << 10;  // the worker reports replay progress at least this often
                                                // (lever A); the publish quantum's size by symmetry, so a
                                                // waiting drain sees progress at the cadence work arrives
//
// The hand-off itself is lock-free: one 64-bit word holds both ends, published (high half, only the
// game thread adds to it) and consumed (low half, only the worker adds to it), so either side reads
// a consistent pair in one load and neither takes the mutex while the other is awake. The mutex and
// the two condition variables are only for sleeping: the worker sleeps when it has caught up, the
// game thread sleeps in a drain. Each sleeper raises its flag under the mutex before its last check,
// and the other side, after its update, notifies only when it sees that flag. All four accesses
// are seq_cst, so either the sleeper's last check sees the update or the updater sees the flag. The
// worker notifies under the mutex, so its wake cannot slip in before the game thread waits. The
// game thread (Publish) notifies without it, since it publishes often and was still queueing on
// the mutex in round 5; a wake it loses that way is caught by the worker's 1 ms bounded wait.
// Before this, every 32 KB publish took the mutex the worker also takes after each batch, and on
// Horizon a contended mutex is a kernel arbitration: 6.7% of the game thread at stock in he2_03
// (the Nov 7 three-thread profile, svcArbitrateLock under GxWorker::Commit).
struct Worker {
    std::mutex mutex;                // sleeping and waking only
    std::condition_variable workCv;  // the game thread published more
    std::condition_variable idleCv;  // the worker caught up with what was published
    std::atomic<uint64_t> ends{0};   // published << 32 | consumed, both byte offsets into the ring
    std::atomic<bool> workerAsleep{false};  // the worker is (about to be) waiting on workCv
    std::atomic<bool> ownerAsleep{false};   // the game thread is (about to be) waiting on idleCv
    // gxfutex: the worker sleeps on this word with Horizon's address arbiter instead of workCv.
    // Publish bumps it before signalling, and the kernel only sleeps the worker while the word
    // still holds the value it read before its last check, so a publish can never slip between
    // that check and the sleep (workCv's unlocked notify can, at a cost of up to 1 ms).
    alignas(4) std::atomic<int32_t> wakeSeq{0};
    bool started = false;
    std::thread thread;
};
constexpr uint32_t PublishedEnd(uint64_t ends) noexcept { return static_cast<uint32_t>(ends >> 32); }
constexpr uint32_t ConsumedEnd(uint64_t ends) noexcept { return static_cast<uint32_t>(ends); }
constexpr bool CaughtUp(uint64_t ends) noexcept { return PublishedEnd(ends) == ConsumedEnd(ends); }
static_assert(kRingBytes <= UINT32_MAX, "ring offsets must fit a half of Worker::ends");
Worker* g_worker = nullptr;
uint64_t g_publishedLocal = 0;  // the owner's copy of Worker::published (a counter, like g_write)

// Totals for the [gxworker] line. The owner is the only writer (a relaxed load and store, as in
// NativeOverrideCounter); the printing thread reads them and keeps what it last printed.
struct Stat {
    std::atomic<uint64_t> value{0};
    uint64_t printed = 0;
    void Add(uint64_t n = 1) noexcept { value.store(value.load(std::memory_order_relaxed) + n, std::memory_order_relaxed); }
    uint64_t TakeDelta() noexcept {
        const uint64_t now = value.load(std::memory_order_relaxed);
        const uint64_t delta = now - printed;
        printed = now;
        return delta;
    }
};
Stat g_records;
Stat g_drains;
Stat g_ringFull;
Stat g_replayErrors;
Stat g_waitMs;           // Threaded: microseconds the game thread waited on the worker, totalled per drain
Stat g_latchMicros;      // phase 2: microseconds PresentFrame's latch waited for the newest frame's copy
Stat g_latchWaits;       // phase 2: latch calls that found the newest frame mark ahead of the drain mark
// The seal witness (gx_worker.h): presents that entered VI_HLE_PresentFrame past its
// reentrancy guard, aurora_end_frame calls that returned, and presents that left by
// exception before sealing. Written on the game thread, read by the printing thread;
// cumulative for the process, never reset.
std::atomic<uint64_t> g_presentsEntered{0};
std::atomic<uint64_t> g_sealsCompleted{0};
std::atomic<uint64_t> g_presentsAbandoned{0};
Stat g_unsafeDrains;     // Threaded: a drain reached while one was already waiting; the call ran unsynchronised
// Written by the worker thread only (its own single writer): the time it spent replaying records,
// and the 1 ms yields it made to core 2's other threads. Busy against the frame time says whether
// the worker is saturated (busy close to the frame) or idles while the game thread runs ahead.
Stat g_workerBusyMicros;
Stat g_workerYields;
// The worker's sleeps that ended on the 1 ms timeout with work already published: a wake that
// was lost (workCv's unlocked notify) or never sent. Each one is up to a millisecond the frame
// waited for nothing. gxfutex should hold this at zero.
Stat g_workerLateWakes;
// Measurement for the slow-boot state (Nov 8: some boots replay the same records ~35% slower for
// the whole session). The worker's own CPU ticks over its replays, against their wall time: equal
// means the replay itself got slower (memory, cache, the work), a gap means core 2's other
// threads held the worker off the core. The owner's drain arrivals: unreplayed bytes at arrival,
// and how its waits ended (woken by the worker, or by its own 1 ms timeout).
Stat g_workerCpuMicros;
Stat g_drainPendingBytes;
Stat g_ownerNotifyWakes;
Stat g_ownerTimeoutWakes;
Stat g_workerChunkWakes;  // lever A: mid-pass progress wakes the worker gave a sleeping owner
Stat g_ownerServiceMicros;   // time the waiting owner spent in the guest timing service
Stat g_ownerServiceCalls;
// Measurement only. The worker's time blocked inside replay on the renderer, by site
// (spm_worker_blocked.h, Switch only): the rest of wall - CPU is the worker being off core 2.
constexpr size_t kWorkerBlockedSites = 7;
#if defined(__SWITCH__)
static_assert(kWorkerBlockedSites == kSpmBlockedSiteCount);
#endif
Stat g_workerBlockedMicros[kWorkerBlockedSites];
// Per presented frame: guest retraces since the last frame (0, 1, 2, 3 or more) and the wall
// interval since it (under 20 ms, 20-30, 30-40, 40 or more), so an average of 1.68 retraces can be
// told apart from a steady cadence.
Stat g_framesByRetraces[4];
// sealdefer: the same retrace histogram, split by the switch's state at each frame boundary
Stat g_sdByRetraces[2][4];
Stat g_sdDeferred, g_sdDrawDoneDeferred, g_sdFireMarkPassed, g_sdLagMicros, g_sdLatchMicros, g_sdSyncMicros,
    g_sdEndFrameMicros;
Stat g_sdFires[static_cast<size_t>(SealFire::Count)];
uint64_t g_sdLagMaxMicros = 0;
struct SdDrainCause {
    uint32_t cause = 0;
    Stat count;
};
SdDrainCause g_sdDrainCauses[8];
Stat g_framesByInterval[4];
Stat g_ownerServiceSkips;    // gxsvclate: timeouts that skipped the service (waited under the threshold)

// The calling thread's CPU time in microseconds (Horizon's per-thread tick count, 19.2 MHz),
// or 0 where it is not available.
uint64_t ThreadCpuMicros() noexcept {
#if defined(__SWITCH__)
    constexpr uint32_t kInfoTypeThreadTickCount = 25u;                     // InfoType_ThreadTickCount (13.0.0+)
    constexpr uint32_t kInfoTypeThreadTickCountDeprecated = 0xF0000002u;  // 1.0.0-12.1.0
    constexpr uint32_t kCurrentThreadHandle = 0xFFFF8000u;                // CUR_THREAD_HANDLE
    uint64_t ticks = 0;
    if (svcGetInfo(&ticks, kInfoTypeThreadTickCount, kCurrentThreadHandle, UINT64_MAX) != 0 &&
        svcGetInfo(&ticks, kInfoTypeThreadTickCountDeprecated, kCurrentThreadHandle, UINT64_MAX) != 0) {
        return 0;
    }
    return ticks * 10 / 192;  // 19.2 MHz ticks to microseconds
#else
    return 0;
#endif
}

// The dflushcoal witness (gx_worker.h): owner-thread state, kept whether or not the
// switch is on (it records facts, so a mid-frame flip reads a current witness) and read
// only by the skip decision. The drain cause DCFlushRange carries is its guest address,
// the same key the cause table prints its name from.
constexpr uint32_t kDcFlushRangeCause = 0x8026D800u;  // DCFlushRange_801a162c
uint64_t g_dflushFrame = 0;          // the production interval in progress; FrameBoundary advances it
uint64_t g_dflushDrainFrame = 0;     // the interval of the last completed DCFlushRange drain
bool g_dflushDrainSeen = false;      // ... if one has completed at all
uint64_t g_dflushRecordsAtDrain = 0; // the g_records total at that completion
Stat g_dflushCoalesced;              // DCFlushRange drains skipped while the switch was on
Stat g_dcNoSyncFree;                 // dcnosync: data-cache ops that returned without waiting
Stat g_natNoSyncSkips;              // natnosync: non-GX natives that skipped a drain with records pending
Stat g_dcNoSyncCopyDrains;           // dcnosync: ops over a screen copy, which still drained

// Records that a DCFlushRange drain has completed in the current production interval:
// the worker has consumed everything submitted so far, and the record total says what
// "so far" was. Called on Drain's completion paths for the flush's cause only (the
// empty-ring return included: with nothing pending the guarantee the drain exists to
// give already holds).
void NoteDcFlushDrained() noexcept {
    g_dflushDrainSeen = true;
    g_dflushDrainFrame = g_dflushFrame;
    g_dflushRecordsAtDrain = g_records.value.load(std::memory_order_relaxed);
}

// True when a DCFlushRange arriving now would only re-wait for work an earlier flush
// in this same interval already waited out: the switch is on, a flush drain completed
// in this interval, and no record has been submitted since it completed (a Reserve is
// the only way in, and the first record after a drain must Reserve — a drained ring
// has no last record to extend). Nothing else about the call changes: the native body
// still runs, after the records that were actually pending.
bool DcFlushRedundant() noexcept {
    return g_dflushCoalRequested.load(std::memory_order_relaxed) && g_dflushDrainSeen &&
           g_dflushDrainFrame == g_dflushFrame &&
           g_records.value.load(std::memory_order_relaxed) == g_dflushRecordsAtDrain;
}
std::atomic<uint64_t> g_peakBytes{0};  // since the last print; the printer swaps it back to zero

// Drains that had work, by cause (DrainCause or a guest address): an open-addressed table the owner
// fills and the printing thread reads. A cause that finds the table full counts as kOther.
constexpr uint32_t kNoCause = 0xFFFFFFFFu;
constexpr size_t kCauseSlots = 512;
struct CauseSlot {
    std::atomic<uint32_t> key{kNoCause};
    Stat count;
    Stat waitMicros;                         // Threaded: this cause's share of the g_waitMs total
    std::atomic<uint64_t> waitMaxMicros{0};  // longest single wait; the printer exchanges it to zero
    void AddWait(uint64_t micros) noexcept {
        waitMicros.Add(micros);
        if (micros > waitMaxMicros.load(std::memory_order_relaxed)) {
            waitMaxMicros.store(micros, std::memory_order_relaxed);
        }
    }
};
CauseSlot g_causes[kCauseSlots];

// Finds the slot a cause counts in, claiming an empty one if needed. Null only when the table is
// full and the cause is not already in it.
CauseSlot* FindCauseSlot(uint32_t cause) noexcept {
    size_t index = (cause * 2654435761u) % kCauseSlots;
    for (size_t probe = 0; probe < kCauseSlots; ++probe) {
        CauseSlot& slot = g_causes[(index + probe) % kCauseSlots];
        const uint32_t key = slot.key.load(std::memory_order_relaxed);
        if (key == cause) {
            return &slot;
        }
        if (key == kNoCause) {
            slot.key.store(cause, std::memory_order_release);
            return &slot;
        }
    }
    return nullptr;
}

// Counts a drain under its cause and returns the slot it counted in (a full table folds the cause
// into kOther's slot, as before; null only when even that has no slot, in which case the drain is
// not counted at all, also as before).
CauseSlot* CountCause(uint32_t cause) noexcept {
    CauseSlot* slot = FindCauseSlot(cause);
    if (slot == nullptr && cause != DrainCause::kOther) {
        slot = FindCauseSlot(DrainCause::kOther);
    }
    if (slot != nullptr) {
        slot->count.Add();
    }
    return slot;
}

const char* FixedCauseName(uint32_t cause) {
    switch (cause) {
    case DrainCause::kOther: return "(other)";
    case DrainCause::kFrame: return "(frame end)";
    case DrainCause::kRingFull: return "(ring full)";
    case DrainCause::kCommit: return "(immediate)";
    case DrainCause::kFifo: return "(FIFO store)";
    case DrainCause::kUnnamedNative: return "(native)";
    case DrainCause::kSelfDefer: return "(self-defer)";
    case DrainCause::kCopyLatch: return "(copy latch)";
    default: return nullptr;
    }
}

// The [gxworker] cause lines list at most this many, this many to a line.
constexpr size_t kCauseMaxEntries = 24;
constexpr size_t kCausesPerLine = 6;

Mode CurrentMode() noexcept { return static_cast<Mode>(g_mode.load(std::memory_order_relaxed)); }

constexpr size_t AlignUp(size_t value) { return (value + (kAlign - 1)) & ~(kAlign - 1); }

RecordHeader* HeaderAt(size_t offset) { return reinterpret_cast<RecordHeader*>(g_ring + offset); }

} // namespace

void RequestMode(Mode mode) noexcept { g_requestedMode.store(static_cast<uint8_t>(mode), std::memory_order_relaxed); }

Mode RequestedMode() noexcept { return static_cast<Mode>(g_requestedMode.load(std::memory_order_relaxed)); }

bool CanRecord() noexcept {
    // gxskip: a sunk frame records nothing (gx_worker.h); its calls run inline into the sink.
    return t_owner && CurrentMode() != Mode::Off && !g_draining && !g_frameSunk && !GxWorkerRecordingBlocked();
}

bool Pending() noexcept { return t_owner && g_write != g_drainMark; }

bool DcNoSyncRequested() noexcept { return g_dcNoSyncRequested.load(std::memory_order_relaxed); }

bool QueueIfAskedRequested() noexcept { return g_queueIfAskedRequested.load(std::memory_order_relaxed); }

bool NoSyncIfAskedRequested() noexcept { return g_noSyncIfAskedRequested.load(std::memory_order_relaxed); }

bool NatNoSyncRequested() noexcept {
    return kNatNoSyncClassifies && g_natNoSyncRequested.load(std::memory_order_relaxed);
}

void NoteNatNoSync() noexcept { g_natNoSyncSkips.Add(); }

void NoteDcNoSync(bool drained) noexcept {
    if (drained) {
        g_dcNoSyncCopyDrains.Add();
    } else {
        g_dcNoSyncFree.Add();
    }
}

namespace {

// Replays the records in [from, to). Immediate: an exception reaches the caller, as the inline
// call's would have; the rest log it and go on, since the game has already run past the call.
void ReplayRange(size_t from, size_t to, bool immediate) {
    size_t read = AlignUp(from);  // `from` is a payload end (a published end); the next record is aligned
    while (read < to) {
        RecordHeader* header = HeaderAt(read);
        void* payload = g_ring + read + sizeof(RecordHeader);
        read = AlignUp(read + sizeof(RecordHeader) + header->size);
        if (immediate) {
            header->replay(payload);
            continue;
        }
        try {
            header->replay(payload);
        } catch (const std::exception& e) {
            g_replayErrors.Add();
            std::fprintf(stderr, "[gxworker] a deferred GX call threw: %s\n", e.what());
        } catch (...) {
            g_replayErrors.Add();
            std::fprintf(stderr, "[gxworker] a deferred GX call threw\n");
        }
    }
}

// A record that does nothing: Reserve writes one over the ring's tail when the next record does
// not fit before the wrap, so the walk steps over the padding like any other record.
void PadReplay(void*) {}

// Replays the records between two counters (the ends word's halves are counters' low halves:
// kRingBytes divides 2^32, so a half names the same ring offset as its counter). A range splits
// at the wrap point; records never straddle it, so each piece is a plain offset range.
void ReplayCounters(uint32_t from, uint32_t to, bool immediate) {
    while (from != to) {
        const uint32_t room = static_cast<uint32_t>(kRingBytes) - static_cast<uint32_t>(from % kRingBytes);
        const uint32_t len = std::min(static_cast<uint32_t>(to - from), room);
        const size_t off = from % kRingBytes;
        ReplayRange(off, off + len, immediate);
        from += len;
    }
}

// The worker's Horizon thread handle while it runs, for the guest profiler (0 = none yet):
// read by SpmGxWorkerThreadHandle below, written once by the worker as it starts.
std::atomic<uint32_t> g_workerThreadHandle{0};

// How long the caught-up worker polls before it sleeps (gxspin).
constexpr auto kWorkerSpin = std::chrono::microseconds(1000);

// Polls Worker::ends for up to kWorkerSpin, yielding every turn. True when work arrived. A
// millisecond covers the gap between 32 KB batches while the game draws (250 us did not:
// round 5 saw no change from gxspin), and every turn yields, so core 2's other threads lose
// nothing to it.
bool SpinForWork(Worker& w) {
    const auto until = std::chrono::steady_clock::now() + kWorkerSpin;
    for (uint32_t turn = 0;; ++turn) {
        if (!CaughtUp(w.ends.load(std::memory_order_seq_cst))) {
            return true;
        }
#if defined(__SWITCH__)
        svcSleepThread(-1);  // a yield: returns at once when nothing else on core 2 is ready
#else
        std::this_thread::yield();
#endif
        if ((turn & 7u) == 7u && std::chrono::steady_clock::now() >= until) {
            return false;
        }
    }
}

// The counter just past the last whole record in [from, to) that ends by from +
// kProgressBytes (frame overlap, lever A): progress chunks must end on record
// boundaries, because ReplayRange runs any record that starts before its `to` in
// full, so a chunk ending mid-record would leave the next chunk reading a payload
// as a header. Walks headers only; every header read here belongs to a published
// record, whose size is final (nothing grows a published record: ExtendLast). All
// arithmetic is in deltas from `from`, so the walk stays correct where the
// counters wrap at 2^32. Always advances at least one whole record, however large,
// so a pass of any size makes progress. Caller contract (WorkerMain is the only
// caller): from != to, both are record-boundary counters, and [from, to) is a
// published range, which tiles by whole records exactly.
uint32_t ProgressChunkEnd(uint32_t from, uint32_t to) {
    const uint32_t soft = std::min(kProgressBytes, static_cast<uint32_t>(to - from));
    uint32_t end = from;
    uint32_t used = 0;  // end - from
    for (;;) {
        const uint32_t start = static_cast<uint32_t>(AlignUp(end));
        const uint32_t advance = (start - end) + static_cast<uint32_t>(sizeof(RecordHeader)) +
                                 HeaderAt(start % kRingBytes)->size;
        if (used != 0 && used + advance > soft) {
            return end;
        }
        used += advance;
        end += advance;
        if (used >= soft) {
            return end;
        }
    }
}

// Adds `delta` to the ends word's consumed half and returns the word as it stands
// after the add (the carry fix). The word is one integer, so a consumed add that
// wraps the low half at a 2^32 boundary carries one byte into the published half:
// the published end would sit one byte past anything the owner published, and a
// later pass could be aimed at a one-byte range there. Only the worker adds to
// the low half, so it can see the wrap coming in its own counter and compensate
// in the same breath: a spanning add is paired with an immediate -2^32, which
// restores the published half before the worker reads the word again. Another
// thread can observe the phantom byte only inside that breath, where every
// reader of the published half either waits on an equality that just reads false
// a moment longer (the CaughtUp tests) or reads a statistic; no pass end is ever
// computed from it, because pass ends come from loads made outside the pair, and
// the owner's own adds (deltas shifted into the high half) commute with the
// compensation. Caller contract: the worker thread, the low half's only writer;
// delta under 2^32 (a chunk delta is bounded by the ring).
uint64_t AddConsumed(Worker& w, uint32_t delta) {
    const uint32_t lowBefore = ConsumedEnd(w.ends.load(std::memory_order_seq_cst));
    const uint64_t added = w.ends.fetch_add(delta, std::memory_order_seq_cst) + delta;
    if (static_cast<uint64_t>(lowBefore) + delta < (uint64_t{1} << 32)) {
        return added;
    }
    return w.ends.fetch_sub(uint64_t{1} << 32, std::memory_order_seq_cst) - (uint64_t{1} << 32);
}

void WorkerMain() {
    t_worker = true;
#if defined(__SWITCH__)
    g_workerThreadHandle.store(threadGetCurHandle(), std::memory_order_release);
    // Core 2, beside Aurora's frame worker: the game thread has core 0 and the GX decode thread core
    // 1. Horizon does not time-slice threads of one priority, so a long replay yields (below).
    svcSetThreadCoreMask(0xFFFF8000u, 2, 1u << 2);
#endif
    Worker& w = *g_worker;
    auto lastBlocked = std::chrono::steady_clock::now();
    // Wakes a drain waiting for the worker to catch up (Worker's comment has the protocol).
    const auto wakeOwner = [&w] {
        if (w.ownerAsleep.load(std::memory_order_seq_cst)) {
            std::lock_guard lock(w.mutex);
            w.idleCv.notify_all();
        }
    };
    for (;;) {
        const uint64_t ends = w.ends.load(std::memory_order_seq_cst);
        if (CaughtUp(ends)) {
            wakeOwner();
            // gxspin: while the game thread is recording, the next 32 KB arrives a fraction of a
            // millisecond later, and sleeping in between makes every publish a kernel wake (the
            // Nov 7 a01aaf1 profile: 4.6% of the game thread in mutexLock under Publish). So
            // poll for a short while first, yielding to core 2's other threads on every turn
            // (Horizon does not time-slice one priority, so a bare spin would hold Aurora's
            // frame worker off the core).
            if (g_gxSpinRequested.load(std::memory_order_relaxed) && SpinForWork(w)) {
                continue;
            }
#if defined(__SWITCH__)
            if (g_gxFutexRequested.load(std::memory_order_relaxed)) {
                // Read the word first, then announce the sleep, then check once more: a Publish
                // after that check bumps the word, and the kernel refuses to sleep on a changed
                // word (it returns at once), so no wake is lost.
                const int32_t seq = w.wakeSeq.load(std::memory_order_seq_cst);
                w.workerAsleep.store(true, std::memory_order_seq_cst);
                if (CaughtUp(w.ends.load(std::memory_order_seq_cst))) {
                    constexpr uint32_t kArbitrationWaitIfEqual = 2;  // ArbitrationType_WaitIfEqual
                    // Still bounded (a 1 ms backstop, as the condition variable has), and counted
                    // when the timeout finds work waiting.
                    const auto sleepStart = std::chrono::steady_clock::now();
                    svcWaitForAddress(&w.wakeSeq, kArbitrationWaitIfEqual, static_cast<int64_t>(seq), 1000000);
                    if (!CaughtUp(w.ends.load(std::memory_order_seq_cst)) &&
                        w.wakeSeq.load(std::memory_order_seq_cst) == seq &&
                        std::chrono::steady_clock::now() - sleepStart >= std::chrono::microseconds(900)) {
                        g_workerLateWakes.Add();
                    }
                }
                w.workerAsleep.store(false, std::memory_order_seq_cst);
                lastBlocked = std::chrono::steady_clock::now();
                continue;
            }
#endif
            std::unique_lock lock(w.mutex);
            w.workerAsleep.store(true, std::memory_order_seq_cst);
            // Bounded, as the backstop for Publish's unlocked notify: re-checks at least once a
            // millisecond while asleep. A timeout that finds work waiting is a lost wake: counted.
            while (CaughtUp(w.ends.load(std::memory_order_seq_cst))) {
                if (w.workCv.wait_for(lock, std::chrono::milliseconds(1)) == std::cv_status::timeout &&
                    !CaughtUp(w.ends.load(std::memory_order_seq_cst))) {
                    g_workerLateWakes.Add();
                }
            }
            w.workerAsleep.store(false, std::memory_order_relaxed);
            lastBlocked = std::chrono::steady_clock::now();
            continue;
        }
        const uint32_t from = ConsumedEnd(ends);
        const uint32_t to = PublishedEnd(ends);
#if defined(__SWITCH__)
        if (std::chrono::steady_clock::now() - lastBlocked > std::chrono::milliseconds(1)) {
            svcSleepThread(-1);  // YieldType_WithoutCoreMigration: let core 2's other threads run
            lastBlocked = std::chrono::steady_clock::now();
            g_workerYields.Add();
        }
#endif
        const auto replayStart = std::chrono::steady_clock::now();
        const uint64_t cpuStart = ThreadCpuMicros();
        // Replay in whole-record pieces and report progress after each (frame overlap,
        // lever A): the ends word's low half used to move only at the end of a whole
        // pass, so a drain waiting on a mark inside the pass (the present latch, above
        // all) saw no progress for the pass's whole length and its 1 ms slices all
        // timed out. After each piece the owner is woken when it is asleep: its own
        // predicate decides whether the piece was the one it waited for, so a full
        // drain just re-checks and sleeps again, and the mid-pass wakes are counted
        // (g_workerChunkWakes) so their cost stays visible. Only the worker adds to
        // the low half, and the chunk deltas sum to exactly (to - from), as the single
        // add did; AddConsumed keeps the published half honest where a chunk add
        // spans a 2^32 boundary (about every 4 GiB of records).
        uint32_t done = from;
        while (done != to) {
            const uint32_t next = ProgressChunkEnd(done, to);
            ReplayCounters(done, next, false);
            const uint64_t after = AddConsumed(w, next - done);
            done = next;
            const bool caughtUp = CaughtUp(after);
            if (caughtUp || w.ownerAsleep.load(std::memory_order_seq_cst)) {
                if (!caughtUp) {
                    g_workerChunkWakes.Add();
                }
                wakeOwner();
            }
        }
        g_workerCpuMicros.Add(ThreadCpuMicros() - cpuStart);
        g_workerBusyMicros.Add(static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - replayStart).count()));
    }
}

void StartWorker() {
    if (g_worker == nullptr) {
        g_worker = new Worker;
    }
    if (g_worker->started) {
        return;
    }
    try {
        g_worker->thread = std::thread(WorkerMain);
        g_worker->started = true;
    } catch (const std::system_error& e) {
        std::fprintf(stderr, "[gxworker] worker thread could not start (%s); records replay on the game thread\n",
                     e.what());
    }
}

bool Threaded() noexcept { return CurrentMode() == Mode::Threaded && g_worker != nullptr && g_worker->started; }

// Hands everything written so far to the worker.
void Publish() {
    if (g_write == g_publishedLocal) {
        return;
    }
    Worker& w = *g_worker;
    w.ends.fetch_add(static_cast<uint64_t>(g_write - g_publishedLocal) << 32, std::memory_order_seq_cst);
    g_publishedLocal = g_write;
    if (w.workerAsleep.load(std::memory_order_seq_cst)) {
        // Notified without the mutex. Taking it here made the game thread queue behind the
        // worker's own sleep and wake on every hand-off (round 5, 11205df: still 6.3% of the
        // game thread in mutexLock under Publish). The price is a wake that can land between
        // the worker's last check and its wait; its wait is a 1 ms wait_for, so that costs at
        // most a millisecond, never a hang.
#if defined(__SWITCH__)
        if (g_gxFutexRequested.load(std::memory_order_relaxed)) {
            constexpr uint32_t kSignalTypeSignal = 0;  // SignalType_Signal
            w.wakeSeq.fetch_add(1, std::memory_order_seq_cst);
            svcSignalToAddress(&w.wakeSeq, kSignalTypeSignal, 0, 1);
            return;
        }
#endif
        w.workCv.notify_one();
    }
}

// Freeze watchdog for the drain waits (issue #33). A drain that is still waiting after 2 s
// logs how far the worker has got, what it waits for and the replay function of the record
// the worker is on, then again every 5 s, flushing stderr each time: without it a freeze
// leaves nothing in stderr.log to say whether the worker is stuck in one record or the
// published end never arrives. The record header is safe to read from here because the game
// thread, the ring's only writer, is the one waiting. Checked only on the 1 ms timeout path,
// so a drain that ends in time pays one clock read per timeout and nothing else.
constexpr auto kLongWaitFirst = std::chrono::seconds(2);
constexpr auto kLongWaitRepeat = std::chrono::seconds(5);

void NoteLongWait(std::unique_lock<std::mutex>& lock, std::chrono::steady_clock::time_point start,
                  std::chrono::steady_clock::time_point& nextLog, uint64_t target) {
    const auto now = std::chrono::steady_clock::now();
    if (now < nextLog) {
        return;
    }
    nextLog = now + kLongWaitRepeat;
    // Unlocked for the print: the SD write can take milliseconds, and the worker takes this
    // mutex to wake the waiter. The caller's wait_for re-checks its predicate on relock.
    lock.unlock();
    const uint64_t ends = g_worker->ends.load(std::memory_order_seq_cst);
    const uint32_t consumed = ConsumedEnd(ends);
    const RecordHeader* header = HeaderAt(AlignUp(consumed % kRingBytes) % kRingBytes);
    const long long waitedMs =
        static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count());
    // The replay pointer is printed beside PadReplay's so the pair resolves against the ELF
    // without knowing where the image was loaded: offset = replay - pad + PadReplay's address.
    std::fprintf(stderr,
                 "[gxworker] drain still waiting after %lld ms: published %u, consumed %u, waiting for %u (%s); "
                 "record at consumed: replay %p, size %u (PadReplay %p)\n",
                 waitedMs, PublishedEnd(ends), consumed,
                 static_cast<uint32_t>(target == UINT64_MAX ? g_publishedLocal : target),
                 target == UINT64_MAX ? "full drain" : "frame mark", reinterpret_cast<void*>(header->replay),
                 header->size, reinterpret_cast<void*>(&PadReplay));
    std::fflush(stderr);
    lock.lock();
}

// Waits until the worker has replayed everything published, servicing the guest's timing about once
// a millisecond as Aurora's own waits do. Returns the microseconds waited
// (the same figure g_waitMs totals), or zero when the worker had already caught up. Reuses the
// start time read below: timing a drain costs no extra clock read.
uint64_t WaitForWorker() {
    Worker& w = *g_worker;
    const auto start = std::chrono::steady_clock::now();
    const auto caughtUp = [&w] { return CaughtUp(w.ends.load(std::memory_order_seq_cst)); };
    bool waited = false;
    if (!caughtUp()) {
        waited = true;
        auto nextLongWaitLog = start + kLongWaitFirst;
        std::unique_lock lock(w.mutex);
        w.ownerAsleep.store(true, std::memory_order_seq_cst);
        while (!caughtUp()) {
            // The 1 ms timeout is also the backstop: a wake that went astray costs a millisecond.
            if (w.idleCv.wait_for(lock, std::chrono::milliseconds(1), caughtUp)) {
                g_ownerNotifyWakes.Add();
                break;
            }
            g_ownerTimeoutWakes.Add();
            NoteLongWait(lock, start, nextLongWaitLog, UINT64_MAX);
            if (g_waitService != nullptr) {
                if (g_gxSvcLateRequested.load(std::memory_order_relaxed) &&
                    std::chrono::steady_clock::now() - start < kServiceAfter) {
                    g_ownerServiceSkips.Add();
                    continue;
                }
                lock.unlock();
                const auto serviceStart = std::chrono::steady_clock::now();
                g_waitService();
                g_ownerServiceMicros.Add(static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                                   std::chrono::steady_clock::now() - serviceStart)
                                                                   .count()));
                g_ownerServiceCalls.Add();
                lock.lock();
            }
        }
        w.ownerAsleep.store(false, std::memory_order_relaxed);
    }
    // No rewind (frame overlap, phase 1): the ends are monotonic counters and the ring wraps,
    // so the next records continue where these stopped. g_publishedLocal already equals g_write
    // (Publish ran before the wait), and the drain's caller records how far it got.
    if (waited) {
        const uint64_t micros =
            static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
        g_waitMs.Add(micros);
        return micros;
    }
    return 0;
}

// The worker's consumed counter rebuilt in full from the ends word: Reserve's epoch rebuild
// (the low half keyed to the published counter's epoch; consumed never passes published and
// what is in flight is far under 2^32, so the epoch is unambiguous, and a stale read only
// ever understates it). Threaded mode only: g_worker must exist.
uint64_t ConsumedCounter() {
    const uint32_t consumedHalf = ConsumedEnd(g_worker->ends.load(std::memory_order_seq_cst));
    uint64_t rebuilt = (g_publishedLocal & ~uint64_t{0xFFFFFFFF}) | consumedHalf;
    if (rebuilt > g_publishedLocal) {
        rebuilt -= uint64_t{1} << 32;
    }
    return rebuilt;
}

// WaitForWorker with a nearer finish line (frame overlap phase 2): waits until the worker's
// consumed counter reaches `target` (a frame mark), not the published end, so the records
// past the mark keep their overlap. The worker's idleCv only fires at full catch-up, so the
// wait polls the ends word on the same 1 ms cadence and with the same timing service (and
// the same gxsvclate skip) as WaitForWorker; the predicate is checked before the first
// slice, so a copy that finished before the wait costs nothing. Returns the microseconds
// waited, as WaitForWorker does.
uint64_t WaitForWorkerUpTo(uint64_t target) {
    Worker& w = *g_worker;
    const auto start = std::chrono::steady_clock::now();
    const auto reached = [target] { return ConsumedCounter() >= target; };
    bool waited = false;
    if (!reached()) {
        waited = true;
        auto nextLongWaitLog = start + kLongWaitFirst;
        std::unique_lock lock(w.mutex);
        w.ownerAsleep.store(true, std::memory_order_seq_cst);
        while (!reached()) {
            if (w.idleCv.wait_for(lock, std::chrono::milliseconds(1), reached)) {
                g_ownerNotifyWakes.Add();
                break;
            }
            g_ownerTimeoutWakes.Add();
            NoteLongWait(lock, start, nextLongWaitLog, target);
            if (g_waitService != nullptr) {
                if (g_gxSvcLateRequested.load(std::memory_order_relaxed) &&
                    std::chrono::steady_clock::now() - start < kServiceAfter) {
                    g_ownerServiceSkips.Add();
                    continue;
                }
                lock.unlock();
                const auto serviceStart = std::chrono::steady_clock::now();
                g_waitService();
                g_ownerServiceMicros.Add(static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                                   std::chrono::steady_clock::now() - serviceStart)
                                                                   .count()));
                g_ownerServiceCalls.Add();
                lock.lock();
            }
        }
        w.ownerAsleep.store(false, std::memory_order_relaxed);
    }
    if (waited) {
        const uint64_t micros =
            static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
        g_waitMs.Add(micros);
        return micros;
    }
    return 0;
}

} // namespace

bool OnWorkerThread() noexcept { return t_worker; }

void SetWaitService(void (*service)()) noexcept { g_waitService = service; }

// Runs pending records up to `target` (a write counter), oldest first. Drain below is this
// with no target: every other caller drains in full. Phase 2's two bounded callers are the
// frame boundary (the previous frame's mark) and the present latch (the newest one). A
// bounded drain keeps the full drain's discipline exactly: the same g_draining guard, the
// same publication, and on an unwind the same per-record progress with no completion
// bookkeeping (the Done below only books a drain that finished). The g_draining case runs
// nothing and, in Threaded mode, counts an unsynchronised drain, as Drain always has: the
// phase 2 latch is careful never to call in that state (it checks g_draining first).
void DrainUpTo(uint32_t cause, uint64_t target) {
    if (!t_owner) {
        return;
    }
    // sealdefer: a drain needs the pending seal first (never from inside a drain: the seal's own
    // latch drains, with the pending flag already cleared)
    if (g_sealPending && !g_draining) {
        FireSeal(SealFire::Drain, cause);
    }
    if (cause == kDcFlushRangeCause && DcFlushRedundant()) {
        // dflushcoal: an earlier flush this frame already drained, and nothing has
        // been recorded since, so there is nothing new for this flush to wait out.
        // Counted apart: never as a drain, never as wait.
        g_dflushCoalesced.Add();
        return;
    }
    if (target > g_write) {
        target = g_write;
    }
    if (g_drainMark >= target) {
        if (cause == kDcFlushRangeCause) {
            NoteDcFlushDrained();
        }
        return;
    }
    if (g_draining) {
        // A sync point reached while the game thread waits on the worker (from the timing service):
        // it cannot wait twice, so the call runs alongside the worker. Counted so a log shows it.
        if (Threaded()) {
            g_unsafeDrains.Add();
        }
        return;
    }
    g_draining = true;
    g_drains.Add();
    CauseSlot* causeSlot = CountCause(cause);
    const uint64_t pendingBytes = g_write - g_drainMark;
    if (pendingBytes > g_peakBytes.load(std::memory_order_relaxed)) {
        g_peakBytes.store(pendingBytes, std::memory_order_relaxed);
    }
    const bool full = target == g_write;
    struct Done {
        uint64_t target;
        bool full;
        bool completed = false;
        ~Done() {
            if (!completed) {
                // The drain unwound (the wait service or a replay threw): per-record progress
                // stands where it fell, but no completion is booked, so the mark never claims
                // a counter the replay did not reach. Only the guard clears.
                g_draining = false;
                return;
            }
            if (full) {
                // This drain replayed everything up to g_write. The counters stay where they are
                // (the ring wraps now); the mark records how far the drain got, and the publish
                // pointer syncs so a later switch to Threaded never republishes what an inline
                // drain already replayed.
                g_drainMark = g_write;
                g_publishedLocal = g_write;
                g_hasLastRecord = false;
            } else {
                // A bounded drain claims only the counter it was asked to reach. The worker
                // may in fact be further along (its consumed end is the truth Reserve reads),
                // but the next inline replay must start from a counter nothing has skipped:
                // records past the target stay pending, the newest one stays growable, and
                // the publish pointer stays where Publish (or the last full drain) left it.
                g_drainMark = target;
            }
            g_draining = false;
        }
    } done{target, full};
    if (Threaded()) {
        Publish();
        {
            const uint64_t ends = g_worker->ends.load(std::memory_order_seq_cst);
            g_drainPendingBytes.Add(PublishedEnd(ends) - ConsumedEnd(ends));
        }
        const uint64_t waitedMicros = full ? WaitForWorker() : WaitForWorkerUpTo(target);
        if (causeSlot != nullptr && waitedMicros != 0) {
            causeSlot->AddWait(waitedMicros);
        }
    } else {
        ReplayCounters(static_cast<uint32_t>(g_drainMark), static_cast<uint32_t>(target),
                       CurrentMode() == Mode::Immediate);
    }
    done.completed = true;
    if (cause == kDcFlushRangeCause) {
        // The flush's drain completed (an Immediate replay that throws does not reach
        // this: the drain did not complete, and the witness keeps its earlier word).
        NoteDcFlushDrained();
    }
}

void Drain(uint32_t cause) { DrainUpTo(cause, UINT64_MAX); }

void PublishNow() {
    if (Threaded()) {
        Publish();
    }
}

void NoteFrameEnd() { g_newestFrameMark = g_write; }

void NotePresentEntered() noexcept { g_presentsEntered.fetch_add(1, std::memory_order_relaxed); }

void NoteSealCompleted() noexcept { g_sealsCompleted.fetch_add(1, std::memory_order_relaxed); }

void NotePresentAbandoned() noexcept { g_presentsAbandoned.fetch_add(1, std::memory_order_relaxed); }

// Phase 2's latch (gx_worker.h): PresentFrame waits here, after the boundary and the sink
// hooks, until replay has passed the newest frame's copy, so the copy's resolve annotation
// lands in its own frame's pass list before aurora_end_frame seals it.
void WaitForFrameMark() {
    if (!t_owner) {
        return;
    }
    const uint64_t target = g_newestFrameMark;
    if (target == 0 || g_drainMark >= target) {
        return;
    }
    g_latchWaits.Add();
    const auto start = std::chrono::steady_clock::now();
    if (g_draining) {
        // This present fired from the wait service inside an outer drain (the AdvanceRetrace
        // gate in vi.cpp). The latch must not route through DrainUpTo here: its refusal
        // counts an unsynchronised drain, and this wait runs nothing unsynchronised. In
        // Threaded mode the worker advances the consumed counter on its own, so poll it in
        // bare slices; no wait service runs in the poll, because the outer wait resumes
        // servicing when this present returns. In the other modes no wait runs inside a
        // replay, so this case cannot arise, and the outer replay is itself the progress.
        if (Threaded()) {
            // The poll terminates because of three facts a reader should check before
            // touching any of them: the outer drain published everything written so far
            // before it waited (DrainUpTo's Publish), CanRecord refuses new records while
            // g_draining holds (so no newer mark can be noted mid-drain: this target is the
            // newest there is), and the worker replays what was published without needing
            // the game thread. The bound is the belt on those braces: if a future change
            // breaks one, the failure is one stale copy and a log line, not a silent freeze.
            const auto deadline = start + std::chrono::milliseconds(250);
            while (ConsumedCounter() < target) {
                if (std::chrono::steady_clock::now() >= deadline) {
                    std::fprintf(stderr, "[gxworker] copy latch poll gave up: mark %llu, consumed %llu\n",
                                 static_cast<unsigned long long>(target),
                                 static_cast<unsigned long long>(ConsumedCounter()));
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    } else {
        DrainUpTo(DrainCause::kCopyLatch, target);
    }
    g_latchMicros.Add(static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count()));
}

void* Reserve(ReplayFn replay, size_t size, size_t align) {
    // sealdefer: the next frame's first record waits for the pending seal (its GX calls must reach
    // Aurora after the previous frame's end_frame)
    if (g_sealPending && t_owner && !g_draining) {
        FireSeal(SealFire::Record);
    }
    if (align > kAlign || size > kRingBytes / 4) {
        return nullptr;
    }
    // Placement in counter space: the record goes at the write counter's ring offset, and when
    // it does not fit before the wrap the tail is padded with a no-op record instead of being
    // straddled. Capacity is judged against how far replay has provably got (the worker's
    // consumed end, or the last drain's mark off the worker): a snapshot of the consumed end
    // only ever understates it, so the ring is never overcommitted.
    for (int attempt = 0;; ++attempt) {
        uint64_t floor = g_drainMark;
        if (Threaded()) {
            // The ends word holds the consumed counter's low half: rebuild the counter in the
            // published counter's epoch (consumed never passes published, and what is in flight
            // is far under 2^32, so the epoch is unambiguous).
            const uint32_t consumedHalf = ConsumedEnd(g_worker->ends.load(std::memory_order_seq_cst));
            uint64_t rebuilt = (g_publishedLocal & ~uint64_t{0xFFFFFFFF}) | consumedHalf;
            if (rebuilt > g_publishedLocal) {
                rebuilt -= uint64_t{1} << 32;
            }
            floor = rebuilt;
        }
        const uint64_t start = AlignUp(g_write);
        const uint64_t off = start % kRingBytes;
        const uint64_t need = sizeof(RecordHeader) + size;
        const uint64_t pad = (off + need > kRingBytes) ? (kRingBytes - off) : 0;
        if (start + pad + AlignUp(need) - floor <= kRingBytes) {
            if (pad != 0) {
                RecordHeader* padHeader = HeaderAt(static_cast<size_t>(off));
                padHeader->replay = &PadReplay;
                padHeader->size = static_cast<uint32_t>(pad - sizeof(RecordHeader));
                padHeader->reserved = 0;
                g_write = start + pad;
            }
            const uint64_t place = start + pad;
            RecordHeader* header = HeaderAt(static_cast<size_t>(place % kRingBytes));
            header->replay = replay;
            header->size = static_cast<uint32_t>(size);
            header->reserved = 0;
            g_lastRecord = place;
            g_hasLastRecord = true;
            g_write = place + need;
            g_reserved = true;
            g_records.Add();
            return g_ring + (place % kRingBytes) + sizeof(RecordHeader);
        }
        if (attempt != 0 || g_draining) {
            return nullptr;
        }
        // Ring full: drain everything (a full drain is the only rewind left) and retry into
        // the emptied ring.
        g_ringFull.Add();
        Drain(DrainCause::kRingFull);
        if (g_draining) {
            return nullptr;
        }
    }
}

void Commit() {
    g_reserved = false;
    if (CurrentMode() == Mode::Immediate) {
        Drain(DrainCause::kCommit);
    } else if (Threaded() && g_write - g_publishedLocal >= kPublishBytes) {
        Publish();
    }
}

void* ExtendLast(ReplayFn replay, size_t extra, void** extraOut) {
    // A published record may be replaying on the worker right now: only an unpublished one grows.
    if (!g_hasLastRecord || g_reserved || g_lastRecord < g_publishedLocal) {
        return nullptr;
    }
    RecordHeader* header = HeaderAt(static_cast<size_t>(g_lastRecord % kRingBytes));
    // The growth may not cross the wrap either: a record whose payload ends at the wrap has no
    // contiguous room at offset 0, and one that would grow past it stops at it.
    const uint64_t writeOff = g_write % kRingBytes;
    if (header->replay != replay || writeOff == 0 || writeOff + extra > kRingBytes) {
        return nullptr;
    }
    *extraOut = g_ring + writeOff;
    header->size += static_cast<uint32_t>(extra);
    g_write += extra;
    return g_ring + (g_lastRecord % kRingBytes) + sizeof(RecordHeader);
}

// The diagnostics that own presented frames while they are on (the gxskip spike and the
// dstep mode, gx_worker.h): either one's request atomic is how the boundary knows, sampled
// here on the owner thread. While one is on, deferral is off at the boundary (below).
bool DiagnosticsActive() noexcept {
    return g_gxSkipRequested.load(std::memory_order_relaxed) ||
           g_dstepRequested.load(std::memory_order_relaxed);
}

// ---- sealdefer (gx_worker.h) ------------------------------------------------------------------
std::atomic<bool> g_sealDeferRequested{false};
bool SealDeferRequested() noexcept { return g_sealDeferRequested.load(std::memory_order_relaxed); }
bool SealPending() noexcept { return g_sealPending; }
bool SealPendingAtMark() noexcept { return g_sealPending && SealDeferRequested() && t_owner && g_write == g_sealMark; }
bool SealDeferEligible() noexcept {
    return SealDeferRequested() && t_owner && Threaded() && !DiagnosticsActive() && !g_draining && !g_sealPending;
}
void SealDeferArm(void (*seal)()) noexcept {
    g_sealFn = seal;
    g_sealMark = g_newestFrameMark;
    g_sealArmedAt = std::chrono::steady_clock::now();
    g_sealPending = true;
    g_sdDeferred.Add();
}
void SealDeferTake() noexcept { g_sealPending = false; }
void FireSeal(SealFire why, uint32_t drainCause) noexcept {
    if (!g_sealPending || !t_owner || g_sealFn == nullptr) {
        return;
    }
    g_sdFires[static_cast<size_t>(why)].Add();
    if (why == SealFire::Drain) {
        // the drain causes behind need-fires, up to eight distinct ones a run
        bool noted = false;
        for (auto& c : g_sdDrainCauses) {
            if (c.count.value.load(std::memory_order_relaxed) != 0 && c.cause == drainCause) {
                c.count.Add();
                noted = true;
                break;
            }
        }
        if (!noted) {
            for (auto& c : g_sdDrainCauses) {
                if (c.count.value.load(std::memory_order_relaxed) == 0) {
                    c.cause = drainCause;
                    c.count.Add();
                    break;
                }
            }
        }
    }
    const bool passed = Threaded() ? ConsumedCounter() >= g_sealMark : g_drainMark >= g_sealMark;
    if (passed) {
        g_sdFireMarkPassed.Add();
    }
    const uint64_t lag = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - g_sealArmedAt).count());
    g_sdLagMicros.Add(lag);
    if (lag > g_sdLagMaxMicros) {
        g_sdLagMaxMicros = lag;
    }
    g_sealFn();
}
void FireSealIfReady(SealFire why) noexcept {
    if (!g_sealPending || !t_owner) {
        return;
    }
    if (Threaded() ? ConsumedCounter() < g_sealMark : g_drainMark < g_sealMark) {
        return;
    }
    FireSeal(why);
}
void NoteSealWaits(uint64_t latchMicros, uint64_t syncMicros, uint64_t endFrameMicros) noexcept {
    g_sdLatchMicros.Add(latchMicros);
    g_sdSyncMicros.Add(syncMicros);
    g_sdEndFrameMicros.Add(endFrameMicros);
}
void NoteDrawDoneDeferred() noexcept { g_sdDrawDoneDeferred.Add(); }

void FrameBoundary() {
    if (!g_hasOwner) {
        g_hasOwner = true;
        t_owner = true;
    }
    if (!t_owner || g_draining) {
        return;
    }
    {
        static uint64_t s_lastRetraces = spm_vi_retrace_total();
        static auto s_lastBoundary = std::chrono::steady_clock::now();
        const uint64_t retraces = spm_vi_retrace_total();
        const auto boundary = std::chrono::steady_clock::now();
        const auto intervalMicros =
            std::chrono::duration_cast<std::chrono::microseconds>(boundary - s_lastBoundary).count();
        g_framesByRetraces[std::min<uint64_t>(retraces - s_lastRetraces, 3)].Add();
        g_sdByRetraces[SealDeferRequested() ? 1 : 0][std::min<uint64_t>(retraces - s_lastRetraces, 3)].Add();
        g_framesByInterval[intervalMicros < 20000 ? 0 : intervalMicros < 30000 ? 1 : intervalMicros < 40000 ? 2 : 3].Add();
        s_lastRetraces = retraces;
        s_lastBoundary = boundary;
    }
    // The production interval that starts now gets the next frame number: the
    // dflushcoal witness only speaks for the interval its drain completed in. This is
    // the presented-frame boundary every [gxworker] window is counted in — the same
    // one the mode switch below applies at.
    ++g_dflushFrame;
    // Frame overlap phase 2: the boundary drains only as far as the PREVIOUS frame's mark,
    // so the frame that just ended (its copy included) is still replaying while the next
    // frame's guest work starts; PresentFrame's latch settles the copy before the seal. A
    // full drain still runs whenever a frame-owning diagnostic is merely requested, gate
    // or not (conservative on purpose: its hooks later in the present flip Aurora's FIFO
    // sink, which a pending tail would replay under, so while one is on, deferral is off
    // at the boundary, which was every boundary's behavior before phase 2 anyway), and as
    // a top-up in the two cases below.
    const bool diagBefore = DiagnosticsActive();
    if (diagBefore) {
        Drain(DrainCause::kFrame);
    } else {
        DrainUpTo(DrainCause::kFrame, g_prevFrameMark);
    }
    if (!diagBefore && DiagnosticsActive()) {
        // A diagnostic engaged during the deferred drain (the atomics are written live from
        // the menu, the dk channel and the debug server): its hooks may flip the sink later
        // in this same present, so the tail goes now.
        Drain(DrainCause::kFrame);
    }
    g_prevFrameMark = g_newestFrameMark;
    const Mode requested = RequestedMode();
    const Mode current = CurrentMode();
    if (requested != current) {
        if (g_write != g_drainMark) {
            // A mode switch applies over an empty ring (StartWorker's precondition, and the
            // mode application below assumes it): top up before switching.
            Drain(DrainCause::kFrame);
        }
        if (requested == Mode::Threaded) {
            StartWorker();  // the ring is empty and the worker idle until the first publish
        }
        std::fprintf(stderr, "[gxworker] mode %u -> %u\n", static_cast<unsigned>(current), static_cast<unsigned>(requested));
        g_mode.store(static_cast<uint8_t>(requested), std::memory_order_relaxed);
        g_engaged.store(requested != Mode::Off ? 1 : 0, std::memory_order_relaxed);
    }
}

// The fps30 cap's gate, defined by the runtime (spm_prepare_graphics.cpp) and declared the
// same way in the deko present path: true only in a map with no Prepare sweep running.
extern "C" bool spm_gameplay_present();

bool GxSkipSunk() noexcept { return g_frameSunk; }

// True while the dstep mode (gx_worker.h), not the spike, owns the presented frames: the
// mode is requested, the spike is not (both on: dstep yields — the two alternations would
// stack into a stream with no shown frames at all), and the gameplay gate is open. Read at
// presented-frame boundaries on the owner thread; the gate cannot move between the two
// boundary hooks of the same frame, so both hooks see the same answer.
bool DstepOwnsFrames() {
    return g_dstepRequested.load(std::memory_order_relaxed) &&
           !g_gxSkipRequested.load(std::memory_order_relaxed) && spm_gameplay_present();
}

void GxSkipPresentedFrame() {
    if (!t_owner) {
        return;
    }
    if (DstepOwnsFrames()) {
        return;  // dstep's boundary hook (called just after this one) does the accounting
                 // and the sink decision for these frames; the [gxskip] buckets stay the
                 // spike's own, so its line never reports another mode's ticks.
    }
    const auto now = std::chrono::steady_clock::now();
    if (g_haveBoundary) {
        const uint64_t us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(now - g_lastBoundary).count());
        (g_frameSunk ? g_sunkBucket : g_renderedBucket).Add(us);
    }
    g_lastBoundary = now;
    g_haveBoundary = true;
    // The next frame's sink state. FrameBoundary has just drained the ring, and the copy that
    // ended this frame already waited for the decode thread (GXCopyDisp's GXDrawDone), so
    // flipping Aurora's sink here cannot catch the frame that just ended mid-replay.
    if (!g_gxSkipRequested.load(std::memory_order_relaxed) || !spm_gameplay_present()) {
        g_frameSunk = false;
        g_skipNext = false;  // parity reset: the first sunk frame is never the first frame back
    } else {
        g_frameSunk = g_skipNext;
        g_skipNext = !g_skipNext;
    }
    AuroraGxSetSink(g_frameSunk);
}

void PrintGxSkipWindow(uint64_t firstFrame, uint64_t lastFrame) {
    if (lastFrame < firstFrame) {
        return;
    }
    const auto sunk = g_sunkBucket.TakeDelta();
    const auto rendered = g_renderedBucket.TakeDelta();
    if (sunk.first == 0) {
        return;  // the spike was off (or never in gameplay) for this whole window
    }
    std::fprintf(stderr,
                 "[gxskip] frames %llu-%llu: %llu sunk ticks at %.2f ms mean, %llu rendered ticks at %.2f ms "
                 "mean (present-to-present intervals, game thread)\n",
                 static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                 static_cast<unsigned long long>(sunk.first), sunk.second,
                 static_cast<unsigned long long>(rendered.first), rendered.second);
}

void DstepPresentedFrame() {
    if (!t_owner) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (DstepOwnsFrames()) {
        // Close the ended tick's interval. The first boundary after the mode engages has
        // nothing of the mode's to close: the frame that just ended was produced before
        // it (g_dstepCurValid is false), and the frame that starts now is the pair's
        // first, sunk, tick.
        if (g_dstepEngaged && g_dstepHaveBoundary && g_dstepCurValid) {
            const uint64_t us = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(now - g_dstepLastBoundary).count());
            g_dstepSpan.Add(us);  // the span takes exactly the intervals the buckets take
            if (g_dstepCurSunk) {
                g_dstepSunkBucket.Add(us);
                g_dstepPairSunkMicros = us;  // the pair stays open until its rendered tick
            } else {
                g_dstepRenderedBucket.Add(us);
                g_dstepShownBucket.Add(g_dstepPairSunkMicros + us);
                g_dstepPairSunkMicros = 0;
            }
        }
        g_dstepEngaged = true;
        g_dstepCurSunk = g_dstepSunkNext;
        g_dstepSunkNext = !g_dstepSunkNext;
        g_dstepCurValid = true;
        // The sink decision for the frame that starts now. FrameBoundary has just drained
        // the ring and the ended frame's copy already waited for the decode thread, the
        // same ordering the spike's flip relies on. GxSkipPresentedFrame ran just before
        // this hook and stood down (DstepOwnsFrames), so this is the boundary's only
        // decision.
        g_frameSunk = g_dstepCurSunk;
        AuroraGxSetSink(g_frameSunk);
    } else {
        // Off, gate shut (title, loads, map changes, saves, the Prepare sweep), or yielded
        // to the spike: the pair state resets, so the first frame back starts a pair and a
        // half-finished pair is dropped uncounted. There is no sink to undo here:
        // GxSkipPresentedFrame has already settled this boundary's sink for every
        // non-dstep case, and a tick in production keeps the state it started with, the
        // same rule the spike's flips follow.
        g_dstepEngaged = false;
        g_dstepSunkNext = true;
        g_dstepCurValid = false;
        g_dstepPairSunkMicros = 0;
    }
    g_dstepLastBoundary = now;
    g_dstepHaveBoundary = true;
}

void PrintDstepWindow(uint64_t firstFrame, uint64_t lastFrame) {
    if (lastFrame < firstFrame) {
        return;
    }
    const auto sunk = g_dstepSunkBucket.TakeDelta();
    const auto rendered = g_dstepRenderedBucket.TakeDelta();
    const auto shown = g_dstepShownBucket.TakeDelta();
    const uint64_t spanMicros = g_dstepSpan.TakeDelta();
    if (sunk.first == 0) {
        return;  // the mode was off (or never in gameplay) for this whole window
    }
    const uint64_t ticks = sunk.first + rendered.first;
    // The engaged span is the ticks' own intervals end to end (accumulated in
    // microseconds as each tick closed, g_dstepSpan), so the rate below is the mode's
    // speed while it was on, untouched by whatever else shared the window. The first
    // hardware print divided a millisecond sum by a million and reported a rate 1000x
    // too high (28078% of full speed for 56 ticks); the span is now counted in the
    // same unit it is divided in, from the same Add calls as the tick buckets, so
    // ticks, shown frames and span cannot drift apart across a disengagement.
    const double spanSec = static_cast<double>(spanMicros) / 1000000.0;
    const double tickRate = spanSec > 0.0 ? static_cast<double>(ticks) / spanSec : 0.0;
    std::fprintf(stderr,
                 "[dstep] frames %llu-%llu: %llu shown frames, %llu guest ticks (%.1f ticks/s, %.0f%% of full "
                 "speed); sunk ticks at %.2f ms mean, rendered ticks at %.2f ms mean, shown frames at %.2f ms "
                 "mean (%.1f shown fps) (intervals over the engaged span, game thread)\n",
                 static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                 static_cast<unsigned long long>(shown.first), static_cast<unsigned long long>(ticks), tickRate,
                 tickRate / 60.0 * 100.0, sunk.second, rendered.second, shown.second,
                 shown.second > 0.0 ? 1000.0 / shown.second : 0.0);
}

extern "C" void spm_vi_retrace_stats(uint64_t* retraces, uint64_t* sleeperWakes, uint64_t* idleNanos);  // vi.cpp

void PrintPerfWindow(uint64_t firstFrame, uint64_t lastFrame, const char* (*nameOf)(uint32_t)) {
    if (lastFrame < firstFrame) {
        return;
    }
    const uint64_t records = g_records.TakeDelta();
    const uint64_t drains = g_drains.TakeDelta();
    const uint64_t full = g_ringFull.TakeDelta();
    const uint64_t errors = g_replayErrors.TakeDelta();
    const uint64_t peak = g_peakBytes.exchange(0, std::memory_order_relaxed);
    const uint64_t waitMicros = g_waitMs.TakeDelta();
    const uint64_t unsafeDrains = g_unsafeDrains.TakeDelta();
    const uint64_t workerBusyMicros = g_workerBusyMicros.TakeDelta();
    const uint64_t workerYields = g_workerYields.TakeDelta();
    const uint64_t workerLateWakes = g_workerLateWakes.TakeDelta();
    const uint64_t workerCpuMicros = g_workerCpuMicros.TakeDelta();
    const uint64_t drainPendingBytes = g_drainPendingBytes.TakeDelta();
    const uint64_t ownerNotifyWakes = g_ownerNotifyWakes.TakeDelta();
    const uint64_t ownerTimeoutWakes = g_ownerTimeoutWakes.TakeDelta();
    const uint64_t workerChunkWakes = g_workerChunkWakes.TakeDelta();
    const uint64_t ownerServiceMicros = g_ownerServiceMicros.TakeDelta();
    const uint64_t ownerServiceCalls = g_ownerServiceCalls.TakeDelta();
    const uint64_t ownerServiceSkips = g_ownerServiceSkips.TakeDelta();
    uint64_t workerBlocked[kWorkerBlockedSites];
    for (size_t i = 0; i < kWorkerBlockedSites; ++i) {
        workerBlocked[i] = g_workerBlockedMicros[i].TakeDelta();
    }
    uint64_t byRetraces[4], byInterval[4];
    for (size_t i = 0; i < 4; ++i) {
        byRetraces[i] = g_framesByRetraces[i].TakeDelta();
        byInterval[i] = g_framesByInterval[i].TakeDelta();
    }
    const uint64_t latchMicros = g_latchMicros.TakeDelta();
    const uint64_t latchWaits = g_latchWaits.TakeDelta();
    const uint64_t presentsEntered = g_presentsEntered.load(std::memory_order_relaxed);
    const uint64_t sealsCompleted = g_sealsCompleted.load(std::memory_order_relaxed);
    const uint64_t presentsAbandoned = g_presentsAbandoned.load(std::memory_order_relaxed);
    const uint64_t sealGap = presentsEntered - sealsCompleted - presentsAbandoned;
    const uint64_t coalesced = g_dflushCoalesced.TakeDelta();
    const uint64_t dcFree = g_dcNoSyncFree.TakeDelta();
    const uint64_t dcCopyDrains = g_dcNoSyncCopyDrains.TakeDelta();
    const uint64_t natSkips = g_natNoSyncSkips.TakeDelta();
    uint64_t viRetraces = 0, viSleeperWakes = 0, viIdleNanos = 0;
    spm_vi_retrace_stats(&viRetraces, &viSleeperWakes, &viIdleNanos);
    const Mode mode = CurrentMode();
    if (mode == Mode::Off && records == 0) {
        return;
    }
    const double frames = static_cast<double>(lastFrame - firstFrame + 1);
    std::fprintf(stderr,
                 "[gxworker] frames %llu-%llu: mode %u, %.0f records and %.0f drains a frame, at most %llu KB "
                 "pending, ring full %llu times, %llu replay errors\n",
                 static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                 static_cast<unsigned>(mode), static_cast<double>(records) / frames,
                 static_cast<double>(drains) / frames, static_cast<unsigned long long>(peak / 1024),
                 static_cast<unsigned long long>(full), static_cast<unsigned long long>(errors));
    if (mode == Mode::Threaded || waitMicros != 0 || unsafeDrains != 0) {
        std::fprintf(stderr,
                     "[gxworker] frames %llu-%llu: game thread waited on the worker %.2f ms a frame, %llu unsynchronised "
                     "drains\n",
                     static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                     static_cast<double>(waitMicros) / 1000.0 / frames, static_cast<unsigned long long>(unsafeDrains));
    }
    if (latchWaits != 0 || latchMicros != 0 || sealGap != 0 || presentsAbandoned != 0) {
        // Phase 2: what the present latch cost, and the seal witness. Presents, seals and
        // abandoned presents are cumulative for the process; the gap (entered minus sealed
        // minus abandoned) is 0 or 1 (1 only with a present in flight as this prints) and
        // the run's last window must read 0. A gap that stays at 1 is a seal that never
        // happened; an abandoned count above 0 means an exception left a present unsealed,
        // which is its own event and does not masquerade as a lost seal.
        std::fprintf(stderr,
                     "[gxworker] frames %llu-%llu: copy latch waited %.2f ms a frame (%llu waits), seals %llu of %llu "
                     "presents (gap %llu, abandoned %llu)\n",
                     static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                     static_cast<double>(latchMicros) / 1000.0 / frames, static_cast<unsigned long long>(latchWaits),
                     static_cast<unsigned long long>(sealsCompleted), static_cast<unsigned long long>(presentsEntered),
                     static_cast<unsigned long long>(sealGap), static_cast<unsigned long long>(presentsAbandoned));
    }
    if (workerBusyMicros != 0) {
        // Measurement only: the worker's own replay time (wall clock inside ReplayRange, so a
        // preemption by core 2's other threads counts as busy) and its voluntary yields.
        std::fprintf(stderr,
                     "[gxworker] frames %llu-%llu: worker replayed records %.2f ms a frame, %.1f yields a frame, "
                     "%.2f late wakes a frame (gxfutex %d)\n",
                     static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                     static_cast<double>(workerBusyMicros) / 1000.0 / frames, static_cast<double>(workerYields) / frames,
                     static_cast<double>(workerLateWakes) / frames,
                     g_gxFutexRequested.load(std::memory_order_relaxed) ? 1 : 0);
        // The slow-boot split: the worker's CPU time inside those replays (0 where the
        // platform has no per-thread tick count), the bytes still unreplayed when the game
        // thread reached a drain, and how its waits there ended.
        std::fprintf(stderr,
                     "[gxworker] frames %llu-%llu: worker cpu in replay %.2f ms a frame, %.1f KB unreplayed at drains a "
                     "frame, owner woken %.2f by the worker and %.2f by timeout a frame, %.2f progress wakes a frame\n",
                     static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                     static_cast<double>(workerCpuMicros) / 1000.0 / frames,
                     static_cast<double>(drainPendingBytes) / 1024.0 / frames,
                     static_cast<double>(ownerNotifyWakes) / frames, static_cast<double>(ownerTimeoutWakes) / frames,
                     static_cast<double>(workerChunkWakes) / frames);
        std::fprintf(stderr,
                     "[gxworker] frames %llu-%llu: owner ran the timing service %.2f times (%.2f ms) a frame while "
                     "waiting, skipped it %.2f times (gxsvclate %d)\n",
                     static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                     static_cast<double>(ownerServiceCalls) / frames,
                     static_cast<double>(ownerServiceMicros) / 1000.0 / frames,
                     static_cast<double>(ownerServiceSkips) / frames,
                     g_gxSvcLateRequested.load(std::memory_order_relaxed) ? 1 : 0);
        std::fprintf(stderr,
                     "[gxworker] frames %llu-%llu: worker blocked in replay, ms a frame: decode queue %.2f, decode sync "
                     "%.2f, frame worker %.2f, staging map %.2f, queue lock %.2f, GPU fence %.2f, shader %.2f\n",
                     static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                     static_cast<double>(workerBlocked[0]) / 1000.0 / frames, static_cast<double>(workerBlocked[1]) / 1000.0 / frames,
                     static_cast<double>(workerBlocked[2]) / 1000.0 / frames, static_cast<double>(workerBlocked[3]) / 1000.0 / frames,
                     static_cast<double>(workerBlocked[4]) / 1000.0 / frames, static_cast<double>(workerBlocked[5]) / 1000.0 / frames,
                     static_cast<double>(workerBlocked[6]) / 1000.0 / frames);
        std::fprintf(stderr,
                     "[gxworker] frames %llu-%llu: frames by retraces 0:%llu 1:%llu 2:%llu 3+:%llu, by interval <20ms:%llu "
                     "20-30ms:%llu 30-40ms:%llu 40ms+:%llu\n",
                     static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                     static_cast<unsigned long long>(byRetraces[0]), static_cast<unsigned long long>(byRetraces[1]),
                     static_cast<unsigned long long>(byRetraces[2]), static_cast<unsigned long long>(byRetraces[3]),
                     static_cast<unsigned long long>(byInterval[0]), static_cast<unsigned long long>(byInterval[1]),
                     static_cast<unsigned long long>(byInterval[2]), static_cast<unsigned long long>(byInterval[3]));
    }
    {
        // [sealdefer]: printed while the switch is on or anything was deferred this window
        const uint64_t deferred = g_sdDeferred.TakeDelta();
        uint64_t fires[static_cast<size_t>(SealFire::Count)];
        uint64_t fireTotal = 0;
        for (size_t i = 0; i < static_cast<size_t>(SealFire::Count); ++i) {
            fires[i] = g_sdFires[i].TakeDelta();
            fireTotal += fires[i];
        }
        const uint64_t drawDone = g_sdDrawDoneDeferred.TakeDelta();
        const uint64_t passed = g_sdFireMarkPassed.TakeDelta();
        const uint64_t lagMicros = g_sdLagMicros.TakeDelta();
        const uint64_t latchMicros = g_sdLatchMicros.TakeDelta();
        const uint64_t syncMicros = g_sdSyncMicros.TakeDelta();
        const uint64_t endMicros = g_sdEndFrameMicros.TakeDelta();
        uint64_t sdRetraces[2][4];
        for (int s = 0; s < 2; ++s) {
            for (int i = 0; i < 4; ++i) {
                sdRetraces[s][i] = g_sdByRetraces[s][i].TakeDelta();
            }
        }
        if (SealDeferRequested() || deferred != 0 || fireTotal != 0) {
            const double f = fireTotal ? static_cast<double>(fireTotal) : 1.0;
            char drains[256];
            int at = 0;
            drains[0] = '\0';
            for (auto& c : g_sdDrainCauses) {
                const uint64_t n = c.count.TakeDelta();
                if (n != 0 && at < static_cast<int>(sizeof drains) - 40) {
                    const char* name = FixedCauseName(c.cause);
                    if (name != nullptr) {
                        at += std::snprintf(drains + at, sizeof drains - at, " drain:%s %llu", name,
                                            static_cast<unsigned long long>(n));
                    } else {
                        at += std::snprintf(drains + at, sizeof drains - at, " drain:0x%08X %llu",
                                            static_cast<unsigned>(c.cause), static_cast<unsigned long long>(n));
                    }
                }
            }
            std::fprintf(stderr,
                         "[sealdefer] frames %llu-%llu: switch %d, seals deferred %llu, drawdone-deferred %llu; fires idle %llu "
                         "pace %llu viwait %llu record %llu drain %llu ensure %llu present %llu retrace %llu exit %llu (by drain "
                         "cause:%s); present to fire %.2f ms mean (max %.2f ms this run); seal waits ms per fire: latch %.3f, "
                         "sync %.3f, end_frame %.3f; mark already passed at %.1f%% of fires\n",
                         static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                         SealDeferRequested() ? 1 : 0, static_cast<unsigned long long>(deferred),
                         static_cast<unsigned long long>(drawDone), static_cast<unsigned long long>(fires[0]),
                         static_cast<unsigned long long>(fires[1]), static_cast<unsigned long long>(fires[2]),
                         static_cast<unsigned long long>(fires[3]), static_cast<unsigned long long>(fires[4]),
                         static_cast<unsigned long long>(fires[5]), static_cast<unsigned long long>(fires[6]),
                         static_cast<unsigned long long>(fires[7]), static_cast<unsigned long long>(fires[8]),
                         at ? drains : " none", static_cast<double>(lagMicros) / 1000.0 / f,
                         static_cast<double>(g_sdLagMaxMicros) / 1000.0, static_cast<double>(latchMicros) / 1000.0 / f,
                         static_cast<double>(syncMicros) / 1000.0 / f, static_cast<double>(endMicros) / 1000.0 / f,
                         fireTotal ? 100.0 * static_cast<double>(passed) / f : 0.0);
            std::fprintf(stderr,
                         "[sealdefer] frames %llu-%llu: frames by retraces with sealdefer off 0:%llu 1:%llu 2:%llu 3+:%llu, "
                         "on 0:%llu 1:%llu 2:%llu 3+:%llu\n",
                         static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                         static_cast<unsigned long long>(sdRetraces[0][0]), static_cast<unsigned long long>(sdRetraces[0][1]),
                         static_cast<unsigned long long>(sdRetraces[0][2]), static_cast<unsigned long long>(sdRetraces[0][3]),
                         static_cast<unsigned long long>(sdRetraces[1][0]), static_cast<unsigned long long>(sdRetraces[1][1]),
                         static_cast<unsigned long long>(sdRetraces[1][2]), static_cast<unsigned long long>(sdRetraces[1][3]));
        }
    }
    {
        // [zfreezelazy]: lazy materialization of the zfreeze reference plane: records are the
        // draws that deferred; mat solves + collapse solves are the eager computations that
        // still ran
        uint64_t zlRecords, zlResFailures, zlMats, zlMatSolves, zlCollapses, zlCollapseSolves, zlWrites,
            zlHighWater;
        aurora_zfl_snapshot(&zlRecords, &zlResFailures, &zlMats, &zlMatSolves, &zlCollapses, &zlCollapseSolves,
                            &zlWrites, &zlHighWater);
        static uint64_t zlPrevRecords = 0, zlPrevResFailures = 0, zlPrevMats = 0, zlPrevMatSolves = 0,
                        zlPrevCollapses = 0, zlPrevCollapseSolves = 0, zlPrevWrites = 0;
        const uint64_t wRecords = zlRecords - zlPrevRecords, wResFailures = zlResFailures - zlPrevResFailures;
        const uint64_t wMats = zlMats - zlPrevMats, wMatSolves = zlMatSolves - zlPrevMatSolves;
        const uint64_t wCollapses = zlCollapses - zlPrevCollapses,
                       wCollapseSolves = zlCollapseSolves - zlPrevCollapseSolves;
        const uint64_t wWrites = zlWrites - zlPrevWrites;
        zlPrevRecords = zlRecords; zlPrevResFailures = zlResFailures; zlPrevMats = zlMats;
        zlPrevMatSolves = zlMatSolves; zlPrevCollapses = zlCollapses; zlPrevCollapseSolves = zlCollapseSolves;
        zlPrevWrites = zlWrites;
        if (wRecords != 0 || wMats != 0 || wCollapses != 0) {
            std::fprintf(stderr,
                         "[zfreezelazy] frames %llu-%llu: records %llu (%.0f a frame), resfail %llu, "
                         "materializations %llu, mat solves %llu, collapses %llu, collapse solves %llu, "
                         "writes %llu, ring high %llu\n",
                         static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                         static_cast<unsigned long long>(wRecords), static_cast<double>(wRecords) / frames,
                         static_cast<unsigned long long>(wResFailures), static_cast<unsigned long long>(wMats),
                         static_cast<unsigned long long>(wMatSolves), static_cast<unsigned long long>(wCollapses),
                         static_cast<unsigned long long>(wCollapseSolves), static_cast<unsigned long long>(wWrites),
                         static_cast<unsigned long long>(zlHighWater));
        }
    }
    if (natSkips != 0) {
        // natnosync's scoreboard: non-GX natives reached with records pending that ran without
        // draining. The wait-by-cause lines below say where the wait landed instead.
        std::fprintf(stderr,
                     "[gxworker] frames %llu-%llu: natnosync ran %.1f non-GX natives a frame without waiting\n",
                     static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                     static_cast<double>(natSkips) / frames);
    }
    if (viRetraces != 0) {
        // Retrace pacing (vi.cpp): about 2 sleeper wakes a frame with the game thread mostly
        // idle means the game paces itself to every other retrace; about 1 means it is late.
        std::fprintf(stderr,
                     "[vi] frames %llu-%llu: %.2f retraces a frame, %.2f found a VIWaitForRetrace sleeper, "
                     "guest idle %.2f ms a frame\n",
                     static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                     static_cast<double>(viRetraces) / frames, static_cast<double>(viSleeperWakes) / frames,
                     static_cast<double>(viIdleNanos) / 1e6 / frames);
    }
    if (coalesced != 0) {
        // dflushcoal's scoreboard (gx_worker.h): flushes that returned without draining
        // in this window. They are in no drain count and no wait figure above or below;
        // the A/B is this count and the DCFlushRange entry in the wait-by-cause lines
        // against the same window with the switch off.
        std::fprintf(stderr,
                     "[gxworker] frames %llu-%llu: dflushcoal skipped %llu DCFlushRange drains (%.1f a frame)\n",
                     static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                     static_cast<unsigned long long>(coalesced), static_cast<double>(coalesced) / frames);
    }
    if (dcFree != 0 || dcCopyDrains != 0) {
        // dcnosync's scoreboard (gx_worker.h): data-cache ops that marked their range dirty
        // without waiting for the worker, and the ones over a screen copy that still waited
        // (those also appear in the drain and wait-by-cause figures, as before).
        std::fprintf(stderr,
                     "[gxworker] frames %llu-%llu: dcnosync ran %llu data-cache ops without waiting (%.1f a frame), "
                     "%llu over screen copies waited as before\n",
                     static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame),
                     static_cast<unsigned long long>(dcFree), static_cast<double>(dcFree) / frames,
                     static_cast<unsigned long long>(dcCopyDrains));
    }

    // What made pending records run, busiest first, as drains a frame. Immediate mode's per-record
    // drains are left out: they say nothing about what the worker will have to wait for. The wait
    // deltas are taken for every claimed slot here (kCommit included), so each window starts clean
    // even for a cause the lines leave out.
    struct CauseWindow {
        uint64_t count;
        uint64_t waitMicros;
        uint64_t waitMaxMicros;
        uint32_t key;
    };
    std::vector<CauseWindow> causes;
    for (CauseSlot& slot : g_causes) {
        const uint32_t key = slot.key.load(std::memory_order_acquire);
        if (key == kNoCause) {
            continue;
        }
        CauseWindow window{slot.count.TakeDelta(), slot.waitMicros.TakeDelta(),
                           slot.waitMaxMicros.exchange(0, std::memory_order_relaxed), key};
        if (window.count != 0 && key != DrainCause::kCommit) {
            causes.push_back(window);
        }
    }
    if (causes.empty()) {
        return;
    }
    char hex[16];
    const auto nameFor = [&hex, nameOf](uint32_t key) -> const char* {
        const char* name = FixedCauseName(key);
        if (name == nullptr && nameOf != nullptr) {
            name = nameOf(key);
        }
        if (name == nullptr) {
            std::snprintf(hex, sizeof(hex), "%08X", key);
            name = hex;
        }
        return name;
    };
    std::sort(causes.begin(), causes.end(),
              [](const CauseWindow& a, const CauseWindow& b) { return a.count > b.count; });
    if (causes.size() > kCauseMaxEntries) {
        causes.resize(kCauseMaxEntries);
    }
    std::fprintf(stderr, "[gxworker] frames %llu-%llu: drains a frame by cause, busiest first:\n",
                 static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame));
    std::string line;
    for (size_t i = 0; i < causes.size(); ++i) {
        char item[160];
        std::snprintf(item, sizeof(item), "%s%s %.1f", line.empty() ? "" : ", ", nameFor(causes[i].key),
                      static_cast<double>(causes[i].count) / frames);
        line += item;
        if ((i + 1) % kCausesPerLine == 0 || i + 1 == causes.size()) {
            std::fprintf(stderr, "[gxworker]   %s\n", line.c_str());
            line.clear();
        }
    }

    // How long those drains kept the game thread waiting on the worker, busiest first, as ms a
    // frame; max is the longest single wait in ms. The entries sum to the window's share of the
    // "game thread waited on the worker" line above, so the two lines cross-check.
    std::vector<const CauseWindow*> waits;
    for (const CauseWindow& window : causes) {
        if (window.waitMicros != 0) {
            waits.push_back(&window);
        }
    }
    if (waits.empty()) {
        return;
    }
    std::sort(waits.begin(), waits.end(),
              [](const CauseWindow* a, const CauseWindow* b) { return a->waitMicros > b->waitMicros; });
    std::fprintf(stderr,
                 "[gxworker] frames %llu-%llu: drain wait ms a frame by cause, busiest first (max = longest single wait, ms):\n",
                 static_cast<unsigned long long>(firstFrame), static_cast<unsigned long long>(lastFrame));
    for (size_t i = 0; i < waits.size(); ++i) {
        char item[192];
        std::snprintf(item, sizeof(item), "%s%s %.2f (max %.2f)", line.empty() ? "" : ", ",
                      nameFor(waits[i]->key), static_cast<double>(waits[i]->waitMicros) / 1000.0 / frames,
                      static_cast<double>(waits[i]->waitMaxMicros) / 1000.0);
        line += item;
        if ((i + 1) % kCausesPerLine == 0 || i + 1 == waits.size()) {
            std::fprintf(stderr, "[gxworker]   %s\n", line.c_str());
            line.clear();
        }
    }
}

} // namespace GxWorker

// The gxskip switch's hook from the deko diag layer (switch/deko/device.cpp), declared there
// the same way as this runtime's other hooks (spm_pose_log_set, spm_rtt_log_set): diag_init
// hands it the dk_diag.txt value once, diag_set forwards every flip. The frame boundary does
// the rest (GxSkipPresentedFrame).
extern "C" void spm_gxskip_set(bool enabled) {
    GxWorker::g_gxSkipRequested.store(enabled, std::memory_order_relaxed);
}

// The dstep mode's hook from the deko diag layer, declared and forwarded exactly like the
// spike's (spm_gxskip_set above): diag_init hands it the dk_diag.txt value once, diag_set
// forwards every flip. The frame boundary does the rest (DstepPresentedFrame).
extern "C" void spm_dstep_set(bool enabled) {
    GxWorker::g_dstepRequested.store(enabled, std::memory_order_relaxed);
}

// The dflushcoal experiment's hook from the deko diag layer, declared and forwarded
// exactly like the spike's: diag_init hands it the dk_diag.txt value once, diag_set
// forwards every flip. Drain reads it on the flush's own path, so a flip lands on the
// next DCFlushRange.
extern "C" void spm_dflushcoal_set(bool enabled) {
    GxWorker::g_dflushCoalRequested.store(enabled, std::memory_order_relaxed);
}

// The dcnosync experiment's hook from the deko diag layer, declared and forwarded exactly
// like the others: diag_init hands it the dk_diag.txt value once, diag_set forwards every
// flip. DcRangeOp reads it on each data-cache op, so a flip lands on the next one.
extern "C" void spm_dcnosync_set(bool enabled) {
    GxWorker::g_dcNoSyncRequested.store(enabled, std::memory_order_relaxed);
}

// The gxspin switch's hook, the same pattern: the worker reads it each time it catches up.
extern "C" bool spm_gxworker_is_current_thread() noexcept { return GxWorker::OnWorkerThread(); }
extern "C" void spm_gxworker_note_blocked(uint32_t site, uint64_t micros) noexcept {
    if (site < GxWorker::kWorkerBlockedSites) {
        GxWorker::g_workerBlockedMicros[site].Add(micros);
    }
}

extern "C" void spm_gxsvclate_set(bool enabled) {
    GxWorker::g_gxSvcLateRequested.store(enabled, std::memory_order_relaxed);
}

extern "C" void spm_gxfutex_set(bool enabled) {
    GxWorker::g_gxFutexRequested.store(enabled, std::memory_order_relaxed);
}

extern "C" void spm_gxspin_set(bool enabled) {
    GxWorker::g_gxSpinRequested.store(enabled, std::memory_order_relaxed);
}

// The kpadnosync experiment's hook, the same pattern: NoSyncIfAsked calls read it at dispatch.
extern "C" void spm_kpadnosync_set(bool enabled) {
    GxWorker::g_noSyncIfAskedRequested.store(enabled, std::memory_order_relaxed);
}

// The natnosync experiment's hook, the same pattern: NativeSyncPoint reads it at every non-GX
// native. Logs once if this build tree's file classification fails, since then it stays inert.
extern "C" void spm_natnosync_set(bool enabled) {
    GxWorker::g_natNoSyncRequested.store(enabled, std::memory_order_relaxed);
    if (enabled && !GxWorker::kNatNoSyncClassifies) {
        std::fprintf(stderr, "[gxworker] natnosync stays off: this build's file paths do not classify (%s)\n", __FILE__);
    }
}

// The guest profiler (guest_profiler.cpp) samples the GX worker on the same ticks as the game
// and decode threads; 0 while no worker thread has started.
extern "C" uint32_t SpmGxWorkerThreadHandle(void) {
    return GxWorker::g_workerThreadHandle.load(std::memory_order_acquire);
}

// The invtexq experiment's hook, the same pattern: QueueIfAsked calls read it at dispatch.
extern "C" void spm_invtexq_set(bool enabled) {
    GxWorker::g_queueIfAskedRequested.store(enabled, std::memory_order_relaxed);
}

// The sealdefer switch's hook (dk_diag "sealdefer", forwarded by the deko3d diag layer): read at
// each present, so a flip takes effect at the next one.
extern "C" void spm_sealdefer_set(bool enabled) {
    GxWorker::g_sealDeferRequested.store(enabled, std::memory_order_relaxed);
    std::fprintf(stderr, "[sealdefer] switch %s\n", enabled ? "on" : "off");
}
