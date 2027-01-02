// Process setup for the Switch NRO, outside the upstream runtime. libnx calls userAppInit() before
// main() and userAppExit() after it returns, so the runtime's own main (runtime/src/main.cpp) runs
// unchanged on top of what this file prepares:
//   - the SD card layout: sdmc:/switch/spm-nx/ holds the NRO's companion files (DSP ROM, pipeline
//     cache, Wii bootstrap NAND, CA bundle: the files the desktop build keeps beside its .exe) and
//     UserData/ (settings, saves, caches, logs). The runtime finds both through the same environment
//     variables its Android build uses (runtime/src/platform/host_platform.cpp);
//   - stderr into UserData/Logs/stderr.log, because RT_LOG writes there and a log file is how a run
//     on the console reports back;
//   - BSD sockets (netplay, nxlink) when the network is up;
//   - a crash handler: a data abort or other exception writes its registers, the NRO's load address
//     and a backtrace to UserData/Logs/crash.txt.
// The card folder this build owns: the normal build's /switch/spm-nx, or the
// trainer build's own folder (SPM_TRAINER, set by switch/cmake/SpmSwitch.cmake).
// Every save, config, cache, log and profile path hangs off this root, so a
// trainer build can never touch the normal build's folder.
#ifndef SPM_APP_ROOT
#define SPM_APP_ROOT "/switch/spm-nx"
#endif

#include <switch.h>

#include <atomic>
#include <cerrno>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unwind.h>

#include "guest_flat_memory.h"
#include "spm_stderr_rotation.h"

namespace {
// Without the "sdmc:" prefix: fsdevMountSdmc makes the SD card the default device, so "/switch/..."
// is the same place, and it is an absolute path to std::filesystem and sqlite. With the prefix both
// treat the path as relative: std::filesystem::create_directories tries to make "sdmc:" and fails
// (the NAND folders), and sqlite's unix VFS looks for "/sdmc:" (Aurora's caches).
constexpr const char* kRoot = SPM_APP_ROOT;
constexpr const char* kUserData = SPM_APP_ROOT "/UserData";
constexpr const char* kLogs = SPM_APP_ROOT "/UserData/Logs";
constexpr const char* kStderrLog = SPM_APP_ROOT "/UserData/Logs/stderr.log";
// The previous run's log, and the staging file rotation verifies before it replaces that log
// (switch/include/spm_stderr_rotation.h). Reporters often relaunch before copying the log off the
// card, and a fresh stderr.log then holds a clean session instead of the one that crashed.
constexpr const char* kStderrPrevLog = SPM_APP_ROOT "/UserData/Logs/stderr.prev.log";
constexpr const char* kStderrPrevStaging = SPM_APP_ROOT "/UserData/Logs/stderr.prev.tmp";

// The crash report goes to its own file through write(): through stderr it came out interleaved with,
// and overwritten by, the other threads' log lines (boot 6).
constexpr const char* kCrashLog = SPM_APP_ROOT "/UserData/Logs/crash.txt";

bool g_sockets = false;
u64 g_mainThreadId = 0;
std::atomic<bool> g_crashing{false};
std::atomic<u64> g_exitingThread{0};  // the thread in userAppExit(), which unmaps guest memory
int g_crashFd = -1;
char g_crashLine[512];

void Say(const char* format, ...) {
    if (g_crashFd < 0) {
        return;
    }
    va_list args;
    va_start(args, format);
    int n = std::vsnprintf(g_crashLine, sizeof(g_crashLine), format, args);
    va_end(args);
    if (n <= 0) {
        return;
    }
    if (n >= static_cast<int>(sizeof(g_crashLine))) {
        n = sizeof(g_crashLine) - 1;
    }
    write(g_crashFd, g_crashLine, static_cast<size_t>(n));
}

const char* ExceptionName(u32 desc) {
    switch (desc) {
    case ThreadExceptionDesc_InstructionAbort: return "instruction abort";
    case ThreadExceptionDesc_MisalignedPC: return "misaligned PC";
    case ThreadExceptionDesc_MisalignedSP: return "misaligned SP";
    case ThreadExceptionDesc_SError: return "SError";
    case ThreadExceptionDesc_BadSVC: return "bad SVC";
    case ThreadExceptionDesc_Trap: return "trap";
    case ThreadExceptionDesc_Other: return "data abort or other";
    default: return "unknown";
    }
}

// The NRO's load address: the start of the code mapping this function is in.
uintptr_t ImageBase() {
    static uintptr_t base;
    if (base == 0) {
        MemoryInfo info{};
        u32 page = 0;
        if (R_SUCCEEDED(svcQueryMemory(&info, &page, reinterpret_cast<uintptr_t>(&ImageBase))) &&
            info.type != MemType_Unmapped) {
            base = info.addr;
        }
    }
    return base;
}

// An address in the NRO also as an offset for addr2line.
void SayAddress(const char* label, uint64_t address) {
    const uintptr_t base = ImageBase();
    if (base != 0 && address >= base && address - base < (1ull << 30)) {
        Say("%s0x%016" PRIx64 " (spm-nx.elf+0x%" PRIx64 ")", label, address, address - base);
    } else {
        Say("%s0x%016" PRIx64, label, address);
    }
}

bool ReadWord(uintptr_t address, uintptr_t* out) {
    if (address == 0 || (address & 7) != 0) {
        return false;
    }
    MemoryInfo info{};
    u32 page = 0;
    if (R_FAILED(svcQueryMemory(&info, &page, address)) || info.type == MemType_Unmapped ||
        (info.perm & Perm_R) == 0 || address + 8 > info.addr + info.size) {
        return false;
    }
    *out = *reinterpret_cast<const uintptr_t*>(address);
    return true;
}

// The stack the frame pointer is in, and whether sp has left it: a stack overflow faults just below.
void SayStack(uint64_t sp, uint64_t fp) {
    MemoryInfo info{};
    u32 page = 0;
    if (fp == 0 || R_FAILED(svcQueryMemory(&info, &page, fp)) || info.type == MemType_Unmapped) {
        return;
    }
    Say("  stack 0x%016" PRIx64 "-0x%016" PRIx64 " (%" PRIu64 " KiB, memory type 0x%" PRIx32 ")", info.addr,
        info.addr + info.size, info.size / 1024, info.type);
    if (sp < info.addr) {
        Say(": sp is 0x%" PRIx64 " bytes below it, a stack overflow", info.addr - sp);
    }
    Say("\n");
}

void MakeDirectory(const char* path) {
    if (mkdir(path, 0777) != 0 && errno != EEXIST) {
        std::fprintf(stderr, "[switch] cannot create %s (errno %d)\n", path, errno);
    }
}
} // namespace

extern "C" {

// runtime/horizon_tls.c: the thread pointer clang's thread_locals use (TPIDR_EL0) for this thread.
void spm_switch_tls_init_main_thread(void);
void spm_switch_tls_check_main_thread(void);
// runtime/guest_flat_memory_horizon.cpp: unmaps the flat guest window, which hbloader needs gone.
void spm_switch_guest_memory_release(void);
// source/pgo_instr_switch.c, linked only into the instrumented-PGO capture build
// (SPM_PGO_INSTRUMENT): weak, so normal builds take the null branch and pay nothing.
void spm_pgo_instr_start(void) __attribute__((weak));
void spm_pgo_instr_dump_now(void) __attribute__((weak));
// source/spm_debug_server.cpp: stops the debug server (dkserver=1 in dk_diag.txt) if
// diag_init started it, so its threads are gone before the socket service closes below.
// Inert when the server never started.
void spm_debug_server_stop(void);
// runtime/src/input_recorder.cpp: finalizes an armed padrec recording, or (the
// pending variant) appends its unsaved records without stopping it. The Nov 5
// re-smoke showed a HOME -> X -> Close running NO shutdown in this process (no
// "[padrec] stopped" line; the stream ended at the last periodic flush, ~20 s
// of reads early). The likely cause (from libnx, see the status hook below)
// is that exit was never locked: the system then ends the process outright,
// already suspended at HOME, and sends no exit request at all. userAppInit
// now locks exit, so the close arrives as an ExitRequest; the status hook
// below finalizes on it, and userAppExit and the
// recorder's own std::atexit registration stay as backstops for the exits that
// unwind (an in-game quit reaches userAppExit through libnx's _exit wiring).
// Every entry point is idempotent and inert when not recording.
void spm_input_flush_at_exit(void);
void spm_input_flush_pending(void);
// switch/sdl3_shim/sdl3_shim_events.c: queues the SDL quit the frame loop turns into the
// normal shutdown (ExitForAuroraWindowClose -> userAppExit). Safe from any thread, once.
void sdl3_shim_request_quit(void);

// The exception handler runs on its own stack: the faulting thread's may be the problem.
alignas(16) u8 __nx_exception_stack[0x4000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);

// Applet status changes, delivered by libnx's message processing
// (appletProcessMessage, reached from the frame loop's pump or the watcher
// thread below): the exit request finalizes an armed recording and asks the
// frame loop to quit, and losing the screen flushes what the run has produced
// so far. If play resumes the recording simply continues.
//
// The exit request only exists because userAppInit locks exit
// (appletLockExit). Without the lock, a HOME > Close never sends one: the
// system ends the process outright, and with the default focus mode
// (SuspendHomeSleep) the process is already suspended at HOME, so no thread
// of ours runs in between. Read from libnx (applet.h on the focus modes and
// appletLockExit), this rather than a wedged frame pump best explains the Nov
// 5 re-smoke losing its last ~20 s; the hardware re-smoke is the proof. With
// the lock, Close resumes the process with ExitRequest and gives it 15 s to
// exit before a forced kill.
//
// The quit request matters when the watcher is the thread that received the
// message: the frame loop's appletMainLoop then never sees it, so without
// this the game would keep running into the 15 s kill instead of shutting
// down through userAppExit (PGO dump, guest memory release, unlock).
void spm_switch_applet_status_hook(AppletHookType type, void* /*param*/) {
    if (type == AppletHookType_OnExitRequest) {
        // One line per exit so a log shows the applet close went through the
        // lock instead of a forced kill (a kill leaves no line at all).
        std::fprintf(stderr, "[switch] exit request received (HOME close)\n");
        spm_input_flush_at_exit();
        sdl3_shim_request_quit();
    } else if (type == AppletHookType_OnFocusState &&
               appletGetFocusState() != AppletFocusState_InFocus) {
        spm_input_flush_pending();
    }
}

// The second applet-message consumer. The frame loop's pump (through the SDL
// shim) runs only while frames advance, and after a close the process is
// resumed out of focus, where nothing guarantees the frame loop keeps
// presenting. The watcher makes sure the ExitRequest is acted on either way.
// libnx tolerates two consumers: whichever thread receives a message runs it
// through the one processing routine, so the status bookkeeping and the hook
// above stay coherent no matter who wins the receive (the loser's receive
// returns "no message", which appletGetMessage passes back without aborting),
// and the recorder flushes behind the hook are mutex-guarded and idempotent.
// The receive is non-blocking; the thread sleeps between empty polls.
void spm_switch_applet_watcher(void) {
    for (;;) {
        u32 msg = 0;
        if (R_SUCCEEDED(appletGetMessage(&msg))) {
            appletProcessMessage(msg);
        } else {
            svcSleepThread(100000000ULL);  // 100 ms
        }
    }
}

AppletHookCookie g_appletHookCookie;

void userAppInit(void) {
    // Before anything that could touch a thread_local: libnx runs the static constructors after this.
    spm_switch_tls_init_main_thread();
    MakeDirectory(kRoot);
    MakeDirectory(kUserData);
    MakeDirectory(kLogs);
    // Keep one run back before this run starts writing. On any rotation failure stderr.log is
    // appended to instead of truncated, so a failed rotation can never lose both logs.
    const SpmStderrRotation::Result rotation =
        SpmStderrRotation::Rotate(kStderrLog, kStderrPrevLog, kStderrPrevStaging);
    if (std::freopen(kStderrLog, rotation.FailedToRotate() ? "a" : "w", stderr) != nullptr) {
        std::setvbuf(stderr, nullptr, _IOLBF, 0);  // line-buffered: a crash keeps the last lines
        using SpmStderrRotation::Outcome;
        switch (rotation.outcome) {
        case Outcome::NoCurrent:
            std::fprintf(stderr, "[switch] stderr rotation: no previous stderr.log, stderr.prev.log kept as it was\n");
            break;
        case Outcome::EmptyCurrent:
            std::fprintf(stderr, "[switch] stderr rotation: stderr.log was empty, stderr.prev.log kept as it was\n");
            break;
        case Outcome::Rotated:
            std::fprintf(stderr, "[switch] stderr rotation: previous run kept as stderr.prev.log (%lld bytes)\n",
                         rotation.previousBytes);
            break;
        case Outcome::RotatedTruncated:
            std::fprintf(stderr,
                         "[switch] stderr rotation: previous run kept as stderr.prev.log, capped at %lld of %lld bytes (head and tail)\n",
                         rotation.previousBytes, rotation.currentBytes);
            break;
        case Outcome::Failed:
            std::fprintf(stderr,
                         "[switch] stderr rotation FAILED at %s (errno %d): appending to stderr.log so no log is lost\n",
                         rotation.stage, rotation.error);
            break;
        }
    }
    spm_switch_tls_check_main_thread();
    // The PGO capture build starts its dump thread now that the SD layout and stderr exist.
    if (spm_pgo_instr_start) spm_pgo_instr_start();
    setenv("WIICOMPILED_RUNTIME_DIR", kRoot, 1);
    setenv("WIICOMPILED_DATA_DIR", kUserData, 1);

    g_sockets = R_SUCCEEDED(socketInitializeDefault());
    svcGetThreadId(&g_mainThreadId, CUR_THREAD_HANDLE);
    ImageBase();

    // Lock exit, so a close from the HOME menu arrives as an ExitRequest (with
    // 15 s to act on it) instead of the system ending the process with nothing
    // of ours run: the hook below finalizes the input recording and the frame
    // loop shuts down through userAppExit, which unlocks again at its end.
    // libnx itself never locks. A game that is hung when the player closes it
    // now takes up to those 15 s to be killed.
    const Result lockRc = appletLockExit();

    // The recorder's applet triggers (above): registered before main() so no
    // status change of the run can precede them.
    appletHook(&g_appletHookCookie, spm_switch_applet_status_hook, nullptr);
    std::thread(spm_switch_applet_watcher).detach();

    AppletType type = appletGetAppletType();
    std::fprintf(stderr, "[switch] spm-nx starting: %s, %s mode, sockets %s\n",
                 type == AppletType_Application || type == AppletType_SystemApplication
                     ? "title takeover"
                     : "applet mode (little memory: launch through a game instead)",
                 appletGetOperationMode() == AppletOperationMode_Console ? "docked" : "handheld",
                 g_sockets ? "up" : "off");
    if (R_FAILED(lockRc))
        std::fprintf(stderr, "[switch] appletLockExit failed (rc 0x%x): a HOME close will skip shutdown\n", lockRc);
}

// Prepare graphics (runtime/src/spm_prepare_graphics.cpp): the console stays awake through a
// sweep nobody touches, and a sweep stuck in a map change starts the program over. The restart
// only exists in title takeover; from the Homebrew Menu the player closes and reopens the game.
void spm_switch_keep_awake(bool on) {
    appletSetAutoSleepDisabled(on);
}

bool spm_switch_restart_program(void) {
    AppletType type = appletGetAppletType();
    if (type != AppletType_Application && type != AppletType_SystemApplication) return false;
    std::fflush(stderr);
    static const char arg[] = "spm-nx prepare graphics";
    Result rc = appletRestartProgram(arg, sizeof arg);
    std::fprintf(stderr, "[switch] restart failed: appletRestartProgram rc 0x%x\n", rc);
    return false;
}

void userAppExit(void) {
    // After main() and the static destructors. A thread still running (the fatal exit leaves
    // Aurora's alive) may touch guest memory once it is unmapped; the crash handler parks it.
    u64 self = 0;
    svcGetThreadId(&self, CUR_THREAD_HANDLE);
    g_exitingThread = self;
    // After a crash the exception handler's _Exit lands here too, still on the crashed thread's
    // small exception stack, with crash.txt already written. The input flush and the debug
    // server's stop take locks and join threads that the crashed thread may hold or be waiting
    // on, so they can hang the exit forever; both are skipped, and the process ends with the
    // report it already has.
    const bool crashed = g_crashing.load();
    std::fprintf(stderr, "[switch] userAppExit: shutting down%s\n", crashed ? " after a crash" : "");
    if (!crashed) {
        // An armed input recording finalizes first: it writes only its own file
        // under UserData/Logs under its own mutex, and nothing below may starve
        // it (the debug server's stop joins its pump thread). On exits that were
        // requested through the applet this is normally a no-op -- the status
        // hook already finalized the recording when the request arrived.
        spm_input_flush_at_exit();
        // The debug server stops next: its threads touch nothing the release unmaps, but they
        // hold the listening socket the socketExit below is about to close under them.
        spm_debug_server_stop();
    }
    // The PGO capture build's final dump comes before the guest memory release: its counters
    // live in instrumented code and data the release does not touch, but nothing after this
    // point is guaranteed to run.
    if (spm_pgo_instr_dump_now) spm_pgo_instr_dump_now();
    spm_switch_guest_memory_release();
    std::fprintf(stderr, "[switch] userAppExit: clean shutdown done\n");
    std::fflush(stderr);
    if (g_sockets) {
        socketExit();
    }
    // Last: libnx requires the exit lock (userAppInit) to be released before
    // the process ends, and appletExit runs right after this function returns.
    appletUnlockExit();
}

void __libnx_exception_handler(ThreadExceptionDump* ctx) {
    u64 threadId = 0;
    svcGetThreadId(&threadId, CUR_THREAD_HANDLE);
    // During exit, another thread's fault is one that outlived the unmapped guest memory, not a
    // crash worth a report over the one that may have caused the exit: it waits, like a second
    // crash does. The exiting thread's own fault is still reported.
    const u64 exiting = g_exitingThread;
    bool expected = false;
    if ((exiting != 0 && exiting != threadId) || !g_crashing.compare_exchange_strong(expected, true)) {
        for (;;) {  // a second thread's exception waits for the first report to end the process
            svcSleepThread(1000000000ULL);
        }
    }
    g_crashFd = open(kCrashLog, O_WRONLY | O_CREAT | O_TRUNC, 0666);

    Say("[switch] CRASH: %s (0x%" PRIx32 ") esr=0x%" PRIx32 " far=0x%016" PRIx64 " on thread %" PRIu64 "%s\n",
        ExceptionName(ctx->error_desc), ctx->error_desc, ctx->esr, ctx->far.x, threadId,
        threadId == g_mainThreadId ? " (the main thread: guest scheduler)" : " (not the main thread)");
    const uint64_t flatBase = reinterpret_cast<uint64_t>(MKW_FLAT_GUEST_BASE);
    if (flatBase != 0 && ctx->far.x >= flatBase && ctx->far.x - flatBase < GuestFlat::kGuestSpaceSize) {
        Say("  -> guest address 0x%08" PRIx64 " through the flat window, where nothing is mapped: a wild "
            "guest pointer or an MMIO read (the window has no page traps)\n",
            ctx->far.x - flatBase);
    }
    SayAddress("  pc=", ctx->pc.x);
    SayAddress(" lr=", ctx->lr.x);
    Say(" sp=0x%016" PRIx64 " fp=0x%016" PRIx64 "\n", ctx->sp.x, ctx->fp.x);
    SayStack(ctx->sp.x, ctx->fp.x);
    for (int i = 0; i < 29; i += 4) {
        Say(" ");
        for (int j = i; j < i + 4 && j < 29; ++j) {
            Say(" x%-2d=0x%016" PRIx64, j, ctx->cpu_gprs[j].x);
        }
        Say("\n");
    }
    Say("  image base=0x%016" PRIxPTR ": aarch64-none-elf-addr2line -f -C -i -e spm-nx.elf <offset>\n",
        ImageBase());
    Say("  backtrace (pc, lr, then the frame records' call sites):\n");
    SayAddress("    #0 ", ctx->pc.x);
    Say("\n");
    SayAddress("    #1 ", ctx->lr.x);
    Say("\n");
    uintptr_t fp = ctx->fp.x;
    for (int depth = 2; fp != 0 && depth < 48; ++depth) {
        uintptr_t next = 0;
        uintptr_t ret = 0;
        if (!ReadWord(fp, &next) || !ReadWord(fp + 8, &ret) || ret == 0) {
            break;
        }
        char label[16];
        std::snprintf(label, sizeof(label), "    #%d ", depth);
        SayAddress(label, ret - 4);
        Say("\n");
        if (next <= fp) {
            break;
        }
        fp = next;
    }
    if (g_crashFd >= 0) {
        close(g_crashFd);
    }
    std::_Exit(EXIT_FAILURE);
}

// The host stack for the runtime's fatal paths (runtime/src/main.cpp FormatHostStackTrace), which
// has no walker on this platform: a std::terminate() reported only the guest's state (boot 7). The
// unwind tables first (C++ code has them), the frame records if they give out early. Offsets are
// for aarch64-none-elf-addr2line -f -C -i -e spm-nx.elf.
namespace {
struct UnwindFrames {
    uintptr_t pcs[48];
    unsigned count = 0;
    unsigned skip = 0;
};

_Unwind_Reason_Code CollectFrame(_Unwind_Context* context, void* argument) {
    auto* frames = static_cast<UnwindFrames*>(argument);
    const uintptr_t pc = _Unwind_GetIP(context);
    if (pc == 0) {
        return _URC_END_OF_STACK;
    }
    if (frames->skip > 0) {
        --frames->skip;
        return _URC_NO_REASON;
    }
    frames->pcs[frames->count++] = pc;
    return frames->count < 48 ? _URC_NO_REASON : _URC_END_OF_STACK;
}
} // namespace

size_t spm_switch_host_backtrace(char* out, size_t size, unsigned skip) {
    if (out == nullptr || size == 0) {
        return 0;
    }
    UnwindFrames frames;
    frames.skip = skip + 1;  // this function
    _Unwind_Backtrace(CollectFrame, &frames);
    const char* method = "unwind tables";
    if (frames.count < 3) {
        frames.count = 0;
        method = "frame records";
        uintptr_t fp = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
        while (fp != 0 && frames.count < 48) {
            uintptr_t next = 0;
            uintptr_t ret = 0;
            if (!ReadWord(fp, &next) || !ReadWord(fp + 8, &ret) || ret == 0) {
                break;
            }
            frames.pcs[frames.count++] = ret;
            if (next <= fp) {
                break;
            }
            fp = next;
        }
    }

    u64 threadId = 0;
    svcGetThreadId(&threadId, CUR_THREAD_HANDLE);
    const uintptr_t base = ImageBase();
    size_t used = 0;
    auto append = [&](const char* format, auto... args) {
        if (used + 1 >= size) {
            return;
        }
        const int n = std::snprintf(out + used, size - used, format, args...);
        if (n > 0) {
            used += static_cast<size_t>(n) < size - used ? static_cast<size_t>(n) : size - used - 1;
        }
    };
    append("[switch] host stack on thread %" PRIu64 "%s (%s; image base 0x%" PRIxPTR
           ", aarch64-none-elf-addr2line -f -C -i -e spm-nx.elf <offset>):\n",
           threadId, threadId == g_mainThreadId ? " (main)" : "", method, base);
    for (unsigned i = 0; i < frames.count; ++i) {
        // Return addresses: the call is the instruction before each.
        const uintptr_t pc = frames.pcs[i] - 4;
        if (base != 0 && pc >= base && pc - base < (1ull << 30)) {
            append("[switch]   #%u spm-nx.elf+0x%" PRIxPTR "\n", i, pc - base);
        } else {
            append("[switch]   #%u 0x%016" PRIxPTR "\n", i, pc);
        }
    }
    return used;
}

} // extern "C"
