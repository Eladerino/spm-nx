// Host tests for the GX worker's record ring (include/gx_worker.h, src/hle/gx/gx_worker.cpp): the
// order records replay in, that a self-deferred call replays the bytes it saw at the call, what
// each mode does, that a drain reached from inside a replay does nothing, that a full ring drains
// rather than drops, that small records coalesce, and that a Deferred failure is contained. The
// Threaded tests run the same checks with the worker thread replaying, plus a randomized stress run;
// build them once with -fsanitize=thread as well.

#include "gx_worker.h"
#include "spm_zfreezelazy.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

// Test addresses with kinds of their own, as gx_call_kinds.inc gives the real ones.
template <> struct GxWorker::KindOf<0x80000010u> { static constexpr Kind kKind = Kind::NoSync; };
template <> struct GxWorker::KindOf<0x80000020u> { static constexpr Kind kKind = Kind::SelfDefer; };
template <> struct GxWorker::KindOf<0x80000030u> { static constexpr Kind kKind = Kind::QueueIfAsked; };
template <> struct GxWorker::KindOf<0x80000040u> { static constexpr Kind kKind = Kind::NoSyncIfAsked; };
extern "C" void spm_kpadnosync_set(bool enabled);
extern "C" void spm_natnosync_set(bool enabled);

extern "C" void spm_invtexq_set(bool enabled);
// Neighbours gx_worker.cpp calls that the console build links for real.
extern "C" uint64_t spm_vi_retrace_total() { return 12345; }
extern "C" bool spm_gameplay_present() { return false; }
extern "C" void spm_vi_retrace_stats(uint64_t* a, uint64_t* b, uint64_t* c) { *a = *b = *c = 0; }
extern "C" void AuroraGxSetSink(bool) {}
#if SPM_ZFREEZE_LAZY
extern "C" void aurora_zfl_snapshot(uint64_t* a, uint64_t* b, uint64_t* c, uint64_t* d, uint64_t* e, uint64_t* f,
                                    uint64_t* g, uint64_t* h) {
    *a = *b = *c = *d = *e = *f = *g = *h = 0;
}
#endif

namespace {

bool g_blocked = false;
std::vector<std::string> g_log;
int g_failures = 0;

void Check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++g_failures;
    }
}

void SetMode(GxWorker::Mode mode) {
    GxWorker::RequestMode(mode);
    GxWorker::FrameBoundary();
}

void Setter(uint32_t a, uint32_t b) { g_log.push_back("set " + std::to_string(a) + " " + std::to_string(b)); }

void Thrower(uint32_t a) {
    g_log.push_back("throw " + std::to_string(a));
    throw std::runtime_error("test");
}

void Getter() {
    // An Inline call: what the inline dispatch does before running one.
    GxWorker::Drain();
    g_log.push_back("get");
}

void ColorFrom(const uint8_t* bytes, uint32_t id) {
    g_log.push_back("color " + std::to_string(id) + " " + std::to_string(bytes[0]) + "," + std::to_string(bytes[1]) +
                    "," + std::to_string(bytes[2]) + "," + std::to_string(bytes[3]));
}

void SetColor(uint8_t* guest, uint32_t id) {
    // A self-deferring body as the GX overrides have it, armed the way the dispatch arms it.
    GxWorker::SelfDeferScope armed;
    GxWorker::DeferOrRun<&ColorFrom>(guest, 4, id);
}

void NestedDrainer(uint32_t a) {
    g_log.push_back("outer " + std::to_string(a));
    GxWorker::Drain();  // a sync point reached inside a replay
    g_log.push_back("outer done " + std::to_string(a));
}

struct Run {
    uint32_t count;
    uint32_t values[1];
};

void ReplayRun(void* payload) {
    const uint32_t* words = static_cast<const uint32_t*>(payload);
    std::string line = "run";
    for (uint32_t i = 0; i < words[0]; ++i) {
        line += " " + std::to_string(words[1 + i]);
    }
    g_log.push_back(line);
}

void RecordRunValue(uint32_t value) {
    void* extra = nullptr;
    if (void* payload = GxWorker::ExtendLast(&ReplayRun, sizeof(uint32_t), &extra)) {
        std::memcpy(extra, &value, sizeof(value));
        ++static_cast<uint32_t*>(payload)[0];
        return;
    }
    void* payload = GxWorker::Reserve(&ReplayRun, 2 * sizeof(uint32_t), alignof(uint32_t));
    uint32_t words[2] = {1, value};
    std::memcpy(payload, words, sizeof(words));
    GxWorker::Commit();
}

bool Same(const std::vector<std::string>& want) {
    if (g_log == want) {
        return true;
    }
    std::fprintf(stderr, "  got:");
    for (const auto& s : g_log) std::fprintf(stderr, " [%s]", s.c_str());
    std::fprintf(stderr, "\n  want:");
    for (const auto& s : want) std::fprintf(stderr, " [%s]", s.c_str());
    std::fprintf(stderr, "\n");
    return false;
}

void TestOffRecordsNothing() {
    SetMode(GxWorker::Mode::Off);
    Check(!GxWorker::Engaged(), "off: not engaged");
    Check(!GxWorker::CanRecord(), "off: cannot record");
}

void TestDeferredOrder() {
    SetMode(GxWorker::Mode::Deferred);
    g_log.clear();
    Check(GxWorker::CanRecord(), "deferred: can record");
    Check(GxWorker::RecordCall<&Setter>(1u, 2u), "deferred: record 1");
    uint8_t guest[4] = {10, 20, 30, 40};
    SetColor(guest, 7);
    Check(GxWorker::RecordCall<&Setter>(3u, 4u), "deferred: record 2");
    Check(g_log.empty(), "deferred: nothing ran before a sync point");
    // The guest overwrites the colour before the replay: the record keeps what the call saw.
    guest[0] = 99;
    Getter();
    Check(Same({"set 1 2", "color 7 10,20,30,40", "set 3 4", "get"}), "deferred: order and captured bytes");
}

void TestImmediateRunsAtOnce() {
    SetMode(GxWorker::Mode::Immediate);
    g_log.clear();
    Check(GxWorker::RecordCall<&Setter>(5u, 6u), "immediate: record");
    Check(Same({"set 5 6"}), "immediate: ran at the call");
    uint8_t guest[4] = {1, 2, 3, 4};
    SetColor(guest, 0);
    Check(Same({"set 5 6", "color 0 1,2,3,4"}), "immediate: self-deferred ran at the call");
}

void TestImmediateThrowsThrough() {
    SetMode(GxWorker::Mode::Immediate);
    g_log.clear();
    bool caught = false;
    try {
        GxWorker::RecordCall<&Thrower>(1u);
    } catch (const std::runtime_error&) {
        caught = true;
    }
    Check(caught, "immediate: a replay's exception reaches the caller");
    Check(GxWorker::RecordCall<&Setter>(1u, 1u), "immediate: ring usable after a throw");
    Check(Same({"throw 1", "set 1 1"}), "immediate: nothing replayed twice after a throw");
}

void TestDeferredContainsThrow() {
    SetMode(GxWorker::Mode::Deferred);
    g_log.clear();
    GxWorker::RecordCall<&Setter>(1u, 0u);
    GxWorker::RecordCall<&Thrower>(2u);
    GxWorker::RecordCall<&Setter>(3u, 0u);
    GxWorker::Drain();
    Check(Same({"set 1 0", "throw 2", "set 3 0"}), "deferred: a throw is logged and the rest replay");
}

void TestNestedDrain() {
    SetMode(GxWorker::Mode::Deferred);
    g_log.clear();
    GxWorker::RecordCall<&NestedDrainer>(1u);
    GxWorker::RecordCall<&Setter>(2u, 0u);
    Check(GxWorker::CanRecord(), "nested: can record outside a replay");
    GxWorker::Drain();
    Check(Same({"outer 1", "outer done 1", "set 2 0"}), "nested: a drain inside a replay is a no-op");
}

void TestRingFullDrains() {
    SetMode(GxWorker::Mode::Deferred);
    g_log.clear();
    // 16-byte header plus 8 bytes of tuple, rounded to 32: 2 MiB holds 65536 of them.
    const uint32_t count = 70000;
    for (uint32_t i = 0; i < count; ++i) {
        if (!GxWorker::RecordCall<&Setter>(i, 0u)) {
            Check(false, "ring full: a record was refused");
            break;
        }
    }
    GxWorker::Drain();
    bool ordered = g_log.size() == count;
    for (uint32_t i = 0; ordered && i < count; ++i) {
        ordered = g_log[i] == "set " + std::to_string(i) + " 0";
    }
    Check(ordered, "ring full: every record replayed once, in order");
}

void TestExtendLast() {
    SetMode(GxWorker::Mode::Deferred);
    g_log.clear();
    RecordRunValue(1);
    RecordRunValue(2);
    RecordRunValue(3);
    GxWorker::RecordCall<&Setter>(9u, 9u);
    RecordRunValue(4);
    GxWorker::Drain();
    Check(Same({"run 1 2 3", "set 9 9", "run 4"}), "extend: consecutive small records share one");
}

void TestBlocked() {
    SetMode(GxWorker::Mode::Deferred);
    g_blocked = true;
    Check(!GxWorker::CanRecord(), "blocked: no records while a display list is built");
    g_blocked = false;
    Check(GxWorker::CanRecord(), "blocked: records again after it");
}

void TestFrameBoundaryDrains() {
    SetMode(GxWorker::Mode::Deferred);
    g_log.clear();
    GxWorker::RecordCall<&Setter>(1u, 1u);
    GxWorker::RequestMode(GxWorker::Mode::Off);
    GxWorker::FrameBoundary();
    Check(Same({"set 1 1"}), "boundary: pending records run before the mode changes");
    Check(!GxWorker::Engaged(), "boundary: off after the boundary");
}

uint32_t g_gameValue = 0;
void SetValueGx(uint32_t v) { g_log.push_back("value " + std::to_string(v)); }
void SetValue(uint32_t v) {
    // A self-deferring scalar setter that keeps a game-side copy, like GXSetCullMode.
    g_gameValue = v;
    GxWorker::DeferCall<&SetValueGx>(v);
}
void GetValue() { g_log.push_back("get " + std::to_string(g_gameValue)); }

void TestNoSyncAndDeferCall() {
    SetMode(GxWorker::Mode::Deferred);
    g_log.clear();
    Check(!GxWorker::Pending(), "nosync: nothing pending at the start");
    Check(GxWorker::DispatchCall<0x80000020u, &SetValue>(7u), "nosync: the setter defers itself");
    Check(GxWorker::Pending(), "nosync: the setter's record is pending");
    // A NoSync call runs in place (the caller runs it) and leaves the record pending.
    Check(!GxWorker::DispatchCall<0x80000010u, &GetValue>(), "nosync: the caller runs it");
    GetValue();
    Check(GxWorker::Pending(), "nosync: still pending after the getter");
    GxWorker::Drain();
    Check(Same({"get 7", "value 7"}), "nosync: the getter saw the game-side value before the replay");
}

void Invalidate() { g_log.push_back("invalidate"); }

void TestQueueIfAsked() {
    SetMode(GxWorker::Mode::Deferred);
    g_log.clear();
    // Off: Inline. The pending setter replays first, then the caller runs the call itself.
    spm_invtexq_set(false);
    Check(GxWorker::DispatchCall<0x80000020u, &SetValue>(3u), "invtexq off: the setter defers itself");
    Check(!GxWorker::DispatchCall<0x80000030u, &Invalidate>(), "invtexq off: the caller runs it");
    Check(!GxWorker::Pending(), "invtexq off: the call drained what was pending");
    Invalidate();
    Check(Same({"value 3", "invalidate"}), "invtexq off: inline, after the pending record");
    // On: Queue. Recorded behind the pending setter, nothing runs until the drain.
    g_log.clear();
    spm_invtexq_set(true);
    Check(GxWorker::DispatchCall<0x80000020u, &SetValue>(4u), "invtexq on: the setter defers itself");
    Check(GxWorker::DispatchCall<0x80000030u, &Invalidate>(), "invtexq on: recorded");
    Check(GxWorker::DispatchCall<0x80000020u, &SetValue>(5u), "invtexq on: a later setter defers itself");
    Check(g_log.empty(), "invtexq on: nothing ran at the calls");
    GxWorker::Drain();
    Check(Same({"value 4", "invalidate", "value 5"}), "invtexq on: replayed in call order");
    spm_invtexq_set(false);
}

void ReadPad() { g_log.push_back("pad"); }

void TestNoSyncIfAsked() {
    SetMode(GxWorker::Mode::Deferred);
    g_log.clear();
    spm_kpadnosync_set(false);
    Check(GxWorker::DispatchCall<0x80000020u, &SetValue>(8u), "kpadnosync off: the setter defers itself");
    Check(!GxWorker::DispatchCall<0x80000040u, &ReadPad>(), "kpadnosync off: the caller runs it");
    Check(!GxWorker::Pending(), "kpadnosync off: the call drained what was pending");
    g_log.clear();
    spm_kpadnosync_set(true);
    Check(GxWorker::DispatchCall<0x80000020u, &SetValue>(9u), "kpadnosync on: the setter defers itself");
    Check(!GxWorker::DispatchCall<0x80000040u, &ReadPad>(), "kpadnosync on: the caller runs it");
    Check(GxWorker::Pending(), "kpadnosync on: the record stays pending");
    GxWorker::Drain();
    Check(Same({"value 9"}), "kpadnosync on: the record replays at the next drain");
    spm_kpadnosync_set(false);
}

// The file classification natnosync relies on (gx_worker.h IsGxLayerFile), on the spellings a
// build tree can give __FILE__.
static_assert(GxWorker::IsGxLayerFile("/home/u/spm-nx/wiicompiled/runtime/src/hle/gx/gx_tev.cpp"));
static_assert(GxWorker::IsGxLayerFile("src/hle/vi.cpp"));
static_assert(GxWorker::IsGxLayerFile("C:\\dev\\spm-nx\\wiicompiled\\runtime\\src\\hle\\os\\os_cache.cpp"));
static_assert(GxWorker::IsGxLayerFile("../src/hle/storage/dvd.cpp"));
static_assert(!GxWorker::IsGxLayerFile("/home/u/spm-nx/wiicompiled/runtime/src/hle/input/kpad.cpp"));
static_assert(!GxWorker::IsGxLayerFile("src/hle/os/os_interrupt.cpp"));
static_assert(!GxWorker::IsGxLayerFile("src/hle/gxx.cpp"));
static_assert(GxWorker::IsGxLayerAddress(0x8028CD50u));   // GXDrawDone
static_assert(GxWorker::IsGxLayerAddress(0x80280E0Cu));   // VIWaitForRetrace
static_assert(!GxWorker::IsGxLayerAddress(0x802DE7B4u));  // KPADRead
static_assert(!GxWorker::IsGxLayerAddress(0x802716B8u));  // OSDisableInterrupts

void TestNatNoSync() {
    SetMode(GxWorker::Mode::Deferred);
    g_log.clear();
    spm_natnosync_set(false);
    Check(GxWorker::DispatchCall<0x80000020u, &SetValue>(10u), "natnosync off: the setter defers itself");
    GxWorker::NativeSyncPoint<0x802DE7B4u, false>();
    Check(!GxWorker::Pending(), "natnosync off: a non-GX native drains");
    g_log.clear();
    spm_natnosync_set(true);
    Check(GxWorker::DispatchCall<0x80000020u, &SetValue>(11u), "natnosync on: the setter defers itself");
    GxWorker::NativeSyncPoint<0x802DE7B4u, false>();
    Check(GxWorker::Pending(), "natnosync on: a non-GX native leaves the record pending");
    GxWorker::NativeSyncPoint<0x801C7160u, true>();
    Check(!GxWorker::Pending(), "natnosync on: a native from a GX-layer file still drains");
    Check(Same({"value 11"}), "natnosync on: the record replayed at the GX-layer native");
    g_log.clear();
    Check(GxWorker::DispatchCall<0x80000020u, &SetValue>(12u), "natnosync on: the setter defers itself again");
    GxWorker::NativeSyncPoint<0x8028CD50u, false>();
    Check(!GxWorker::Pending(), "natnosync on: an address in the GX library drains whatever its file");
    Check(Same({"value 12"}), "natnosync on: replayed in order");
    g_log.clear();
    Check(GxWorker::DispatchCall<0x80000020u, &SetValue>(13u), "natnosync on: a setter before the pad read");
    Check(!GxWorker::DispatchCall<0x80000040u, &ReadPad>(), "natnosync on: the pad read runs at the call");
    Check(GxWorker::Pending(), "natnosync on: the pad read (kpadnosync off) leaves the record pending");
    GxWorker::Drain();
    spm_natnosync_set(false);
}

const char* TestName(uint32_t address) { return address == 0x80001234u ? "GXGetTest" : nullptr; }

void TestDrainCausesPrint() {
    SetMode(GxWorker::Mode::Deferred);
    GxWorker::PrintPerfWindow(1, 1, &TestName);  // clears what earlier tests counted
    for (int i = 0; i < 3; ++i) {
        GxWorker::RecordCall<&Setter>(1u, 1u);
        GxWorker::Drain(0x80001234u);
    }
    GxWorker::RecordCall<&Setter>(1u, 1u);
    GxWorker::Drain(0x80005678u);
    GxWorker::Drain(0x80005678u);  // nothing pending: not counted
    std::fprintf(stderr, "expect: GXGetTest 3.0, 80005678 1.0\n");
    GxWorker::PrintPerfWindow(1, 1, &TestName);
}

// ---- Threaded mode ---------------------------------------------------------------------------

void TestThreadedOrder() {
    SetMode(GxWorker::Mode::Threaded);
    g_log.clear();
    Check(GxWorker::RecordCall<&Setter>(1u, 2u), "threaded: record 1");
    uint8_t guest[4] = {10, 20, 30, 40};
    SetColor(guest, 7);
    Check(GxWorker::RecordCall<&Setter>(3u, 4u), "threaded: record 2");
    guest[0] = 99;
    Getter();
    Check(Same({"set 1 2", "color 7 10,20,30,40", "set 3 4", "get"}), "threaded: order and captured bytes");
}

void TestThreadedContainsThrowAndNestedDrain() {
    SetMode(GxWorker::Mode::Threaded);
    g_log.clear();
    GxWorker::RecordCall<&Setter>(1u, 0u);
    GxWorker::RecordCall<&Thrower>(2u);
    GxWorker::RecordCall<&NestedDrainer>(3u);
    GxWorker::RecordCall<&Setter>(4u, 0u);
    GxWorker::Drain();
    Check(Same({"set 1 0", "throw 2", "outer 3", "outer done 3", "set 4 0"}),
          "threaded: a throw is contained and a drain inside a replay does nothing");
}

void TestThreadedRingFull() {
    SetMode(GxWorker::Mode::Threaded);
    g_log.clear();
    const uint32_t count = 200000;  // about three ring's worth
    for (uint32_t i = 0; i < count; ++i) {
        if (!GxWorker::RecordCall<&Setter>(i, 1u)) {
            Check(false, "threaded ring full: a record was refused");
            break;
        }
    }
    GxWorker::Drain();
    bool ordered = g_log.size() == count;
    for (uint32_t i = 0; ordered && i < count; ++i) {
        ordered = g_log[i] == "set " + std::to_string(i) + " 1";
    }
    Check(ordered, "threaded ring full: every record replayed once, in order");
}

void TestThreadedExtendLast() {
    // Enough runs that the game thread publishes between extensions: a published run must not grow.
    SetMode(GxWorker::Mode::Threaded);
    g_log.clear();
    std::vector<uint32_t> want;
    for (uint32_t i = 0; i < 40000; ++i) {
        RecordRunValue(i);
        want.push_back(i);
        if (i % 997 == 0) {
            GxWorker::RecordCall<&Setter>(i, 7u);
        }
    }
    GxWorker::Drain();
    std::vector<uint32_t> got;
    for (const std::string& line : g_log) {
        if (line.rfind("run", 0) != 0) {
            continue;
        }
        size_t pos = 3;
        while (pos < line.size()) {
            got.push_back(static_cast<uint32_t>(std::stoul(line.substr(pos + 1))));
            pos = line.find(' ', pos + 1);
            if (pos == std::string::npos) {
                break;
            }
        }
    }
    Check(got == want, "threaded extend: every value replayed once, in order, across publishes");
}

std::atomic<int> g_serviced{0};
void Service() { g_serviced.fetch_add(1); }
void SlowSetter(uint32_t a) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    g_log.push_back("slow " + std::to_string(a));
}

void TestThreadedWaitServices() {
    SetMode(GxWorker::Mode::Threaded);
    g_log.clear();
    GxWorker::SetWaitService(&Service);
    g_serviced = 0;
    GxWorker::RecordCall<&SlowSetter>(1u);
    GxWorker::Drain();
    GxWorker::SetWaitService(nullptr);
    Check(Same({"slow 1"}), "threaded wait: the slow record ran");
    Check(g_serviced.load() > 0, "threaded wait: the drain serviced guest timing while it waited");
    Check(!GxWorker::OnWorkerThread(), "threaded wait: the test thread is not the worker");
}

bool g_onWorker = false;
void NoteThread() { g_onWorker = GxWorker::OnWorkerThread(); }

void TestThreadedRunsOnWorker() {
    SetMode(GxWorker::Mode::Threaded);
    g_onWorker = false;
    GxWorker::RecordCall<&NoteThread>();
    GxWorker::Drain();
    Check(g_onWorker, "threaded: records replay on the worker thread");
}

// Random records, coalesced runs, self-deferred bytes the guest overwrites, drains and frame
// boundaries, compared against the order the game thread made them in.
void TestThreadedStress(uint32_t seed) {
    SetMode(GxWorker::Mode::Threaded);
    g_log.clear();
    std::mt19937 rng(seed);
    std::vector<std::string> want;
    std::vector<uint32_t> pendingRun;  // values in the run currently being extended, for `want`
    auto flushRun = [&] {
        if (pendingRun.empty()) return;
        std::string line = "run";
        for (uint32_t v : pendingRun) line += " " + std::to_string(v);
        want.push_back(line);
        pendingRun.clear();
    };
    uint8_t guest[4] = {};
    for (uint32_t i = 0; i < 60000; ++i) {
        const uint32_t op = rng() % 100;
        if (op < 50) {
            flushRun();
            GxWorker::RecordCall<&Setter>(i, op);
            want.push_back("set " + std::to_string(i) + " " + std::to_string(op));
        } else if (op < 80) {
            // A run grows only while it is the newest record and unpublished; otherwise a new one
            // starts. Either way the values come out in order, so compare the flattened values.
            RecordRunValue(i);
            pendingRun.push_back(i);
        } else if (op < 92) {
            flushRun();
            for (auto& b : guest) b = static_cast<uint8_t>(rng());
            SetColor(guest, i);
            want.push_back("color " + std::to_string(i) + " " + std::to_string(guest[0]) + "," + std::to_string(guest[1]) +
                           "," + std::to_string(guest[2]) + "," + std::to_string(guest[3]));
            guest[0] ^= 0xFF;  // the guest changes it before the replay
        } else if (op < 98) {
            flushRun();
            Getter();
            want.push_back("get");
        } else {
            flushRun();
            GxWorker::FrameBoundary();
        }
    }
    flushRun();
    GxWorker::Drain();
    // Runs may have been split at publish points: compare with run lines flattened to values.
    auto flatten = [](const std::vector<std::string>& lines) {
        std::vector<std::string> out;
        for (const std::string& line : lines) {
            if (line.rfind("run", 0) == 0) {
                size_t pos = 3;
                while (pos != std::string::npos && pos < line.size()) {
                    const size_t next = line.find(' ', pos + 1);
                    out.push_back("v" + line.substr(pos + 1, next == std::string::npos ? std::string::npos : next - pos - 1));
                    pos = next;
                }
            } else {
                out.push_back(line);
            }
        }
        return out;
    };
    const bool same = flatten(g_log) == flatten(want);
    if (!same) std::fprintf(stderr, "  stress seed %u: %zu lines replayed, %zu expected\n", seed, g_log.size(), want.size());
    Check(same, "threaded stress: every record replayed once, in order, with the bytes it saw");
}

// ---- Issue 33: a texture bind must not record under the texture table lock -------------------
//
// gx_texture.cpp cannot link into this host test (Aurora, guest memory, the HLE
// table), so this models its exact sequence against the real ring, the real
// Threaded drain wait and the real wait service: a table under a non-recursive
// mutex, a load that writes its entry back (needsUpload cleared), snapshots the
// object bytes, drops the lock, and only then records the bind. The ring is
// filled behind a blocked worker so the bind's own Reserve is the record that
// drains in full, and the wait service the drain runs is the callback from the
// freeze: guest code whose cache op marks the texture dirty under the same
// mutex (and rebuilds the live object, the other thing a callback may do).
// Recording under the lock hangs this test in the service's lock, exactly as
// the console froze; copying the live object after Reserve replays the rebuilt
// bytes; writing the entry back after the bind would clear the dirty mark.

std::mutex g_texTableMutex;
struct TexTableEntry {
    uint8_t obj[64];
    bool needsUpload = true;
};
TexTableEntry g_texEntry;
std::atomic<bool> g_texBlockerEntered{false};
std::atomic<bool> g_texBlockerRelease{false};
std::atomic<int> g_texServiceCalls{0};

void TexBlocker(uint32_t) {
    g_texBlockerEntered = true;
    while (!g_texBlockerRelease.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void TexFiller(void*) {}

// The guest timing service a drain wait runs: a cache op in an audio callback,
// marking the texture dirty under the table lock, then a rebuild of the live
// object. Releases the worker so the drain can finish once it has run.
void TexDirtyService() {
    if (g_texServiceCalls.fetch_add(1) == 0) {
        std::lock_guard<std::mutex> guard(g_texTableMutex);
        g_texEntry.needsUpload = true;
        std::memset(g_texEntry.obj, 0xB2, sizeof(g_texEntry.obj));
    }
    g_texBlockerRelease = true;
}

void TexBindFrom(const uint8_t* bytes, uint32_t tid) {
    bool snapshot = true;
    for (size_t i = 0; i < sizeof(g_texEntry.obj); ++i) {
        snapshot = snapshot && bytes[i] == 0xA1;
    }
    g_log.push_back("bind " + std::to_string(tid) + (snapshot ? " snapshot" : " rebuilt"));
}

void TestThreadedTexBindReentrantDirty() {
    SetMode(GxWorker::Mode::Threaded);
    GxWorker::Drain();
    g_log.clear();
    {
        std::lock_guard<std::mutex> guard(g_texTableMutex);
        std::memset(g_texEntry.obj, 0xA1, sizeof(g_texEntry.obj));
        g_texEntry.needsUpload = true;
    }
    g_texBlockerEntered = false;
    g_texBlockerRelease = false;
    g_texServiceCalls = 0;
    GxWorker::RecordCall<&TexBlocker>(1u);
    GxWorker::PublishNow();
    while (!g_texBlockerEntered.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    // About 2 MiB of ring behind the blocked worker: 500 records of 4 KiB
    // leave less room than the bind record below needs, whichever offset the
    // ring was at (a wrap pad is under one filler), and no filler drains.
    for (int i = 0; i < 500; ++i) {
        void* payload = GxWorker::Reserve(&TexFiller, 4080, 16);
        Check(payload != nullptr, "tex bind: a filler record was refused");
        if (payload == nullptr) {
            break;
        }
        GxWorker::Commit();
    }
    GxWorker::SetWaitService(&TexDirtyService);
    // The load, as gx_texture.cpp has it: writeback and snapshot under the
    // lock, record after dropping it. The snapshot buffer is the object bytes
    // plus padding the real record does not need, only so this bind is
    // certainly the record that finds the ring full.
    static uint8_t snapshot[64 * 1024];
    {
        std::lock_guard<std::mutex> guard(g_texTableMutex);
        g_texEntry.needsUpload = false;
        std::memcpy(snapshot, g_texEntry.obj, sizeof(g_texEntry.obj));
    }
    {
        GxWorker::SelfDeferScope armed;
        GxWorker::DeferOrRun<&TexBindFrom>(snapshot, sizeof(snapshot), 3u);
    }
    GxWorker::Drain();
    GxWorker::SetWaitService(nullptr);
    Check(g_texServiceCalls.load() > 0, "tex bind: the ring-full drain serviced the callback");
    Check(Same({"bind 3 snapshot"}), "tex bind: the bind replayed the loaded object, not the rebuilt one");
    std::lock_guard<std::mutex> guard(g_texTableMutex);
    Check(g_texEntry.needsUpload, "tex bind: the dirty mark from the drain callback stands");
}

} // namespace

bool GxWorkerRecordingBlocked() noexcept { return g_blocked; }

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "texbind") {
        TestThreadedTexBindReentrantDirty();
        SetMode(GxWorker::Mode::Off);
        if (g_failures != 0) {
            std::fprintf(stderr, "%d failures\n", g_failures);
            return 1;
        }
        std::printf("gx_worker_tests texbind: all passed\n");
        return 0;
    }
    TestOffRecordsNothing();
    TestDeferredOrder();
    TestImmediateRunsAtOnce();
    TestImmediateThrowsThrough();
    TestDeferredContainsThrow();
    TestNestedDrain();
    TestRingFullDrains();
    TestExtendLast();
    TestBlocked();
    TestFrameBoundaryDrains();
    TestDrainCausesPrint();
    TestNoSyncAndDeferCall();
    TestQueueIfAsked();
    TestNoSyncIfAsked();
    TestNatNoSync();
    TestThreadedOrder();
    TestThreadedContainsThrowAndNestedDrain();
    TestThreadedRingFull();
    TestThreadedExtendLast();
    TestThreadedWaitServices();
    TestThreadedTexBindReentrantDirty();
    TestThreadedRunsOnWorker();
    for (uint32_t seed = 1; seed <= 8; ++seed) {
        TestThreadedStress(seed);
    }
    SetMode(GxWorker::Mode::Off);
    if (g_failures != 0) {
        std::fprintf(stderr, "%d failures\n", g_failures);
        return 1;
    }
    std::printf("gx_worker_tests: all passed\n");
    return 0;
}
