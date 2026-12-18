// Keeping one run of stderr back, without ever losing both logs.
//
// userAppInit reopens stderr.log on every boot, so a reporter who launches the game again before
// copying the log off the card loses the run that went wrong (issue #30 needed a second full repro
// for exactly that). The previous run is therefore kept as stderr.prev.log.
//
// A bare remove(prev) + rename(current, prev) is not safe enough for that job: FAT rename does not
// replace, so the old copy has to go first, and then a missing current log destroys the previous
// copy for nothing while a failed rename followed by freopen("w") truncates the current one too.
// So the bounded copy is staged and verified first, and the previous log is only removed once a
// good copy of the current one exists beside it:
//
//   - current missing or empty: nothing is touched, the previous log survives as it was;
//   - otherwise a copy of current is written to the staging file and its size checked. A log over
//     the cap keeps its head (the boot lines) and its tail (where the run went wrong), with a
//     marker naming the bytes omitted from the middle, so stderr.prev.log never exceeds the cap;
//   - only then is the old previous log removed and the staging file renamed over its name;
//   - any failure at any stage reports Failed, and the caller appends to stderr.log instead of
//     truncating it. The current log is still whole, the previous one is still there unless the
//     verified staging copy had already replaced its job, and the next boot tries again.
//
// The current log itself is not capped while a run is writing it; the cap bounds what rotation
// keeps. Power loss mid-rotation can leave the staging file behind, which the next boot simply
// overwrites from the still-present current log. Header-only and libnx-free so the host test
// (switch/tests/stderr_rotation_test.cpp) can drive the real filesystem paths, with the rename and
// remove calls injectable so their failure paths are testable too.
#pragma once

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>

namespace SpmStderrRotation {

// 16 MiB: well over a normal session and over the largest diagnostic logs seen, small enough that
// keeping a second log is not a card-space problem.
inline constexpr long long kPreviousLogCapBytes = 16LL * 1024 * 1024;
inline constexpr long long kKeptHeadBytes = 64LL * 1024;

enum class Outcome {
    NoCurrent,        // no stderr.log: previous untouched, start fresh
    EmptyCurrent,     // stderr.log is empty: previous untouched, start fresh
    Rotated,          // previous is the whole old current log
    RotatedTruncated, // previous is the capped head + marker + tail of the old current log
    Failed,           // nothing was truncated; the caller must append, not reopen with "w"
};

struct Result {
    Outcome outcome = Outcome::Failed;
    const char* stage = "none"; // failing stage, for the log line
    int error = 0;              // errno at the failing call
    long long currentBytes = 0;
    long long previousBytes = 0; // size rotation wrote (or tried to write) for the previous log

    bool FailedToRotate() const { return outcome == Outcome::Failed; }
};

// The two filesystem calls whose failure must be testable. Production uses std::rename/std::remove.
struct Ops {
    int (*renameFile)(const char*, const char*) = &std::rename;
    int (*removeFile)(const char*) = &std::remove;
};

namespace detail {

inline Result Fail(Result result, const char* stage, int error) {
    result.outcome = Outcome::Failed;
    result.stage = stage;
    result.error = error;
    return result;
}

// Exactly `bytes` from in to out; a short read is a failure, not a shorter log.
inline bool CopyExact(std::FILE* in, std::FILE* out, long long bytes) {
    char buffer[4096];
    while (bytes > 0) {
        const size_t want = bytes < static_cast<long long>(sizeof(buffer))
                                ? static_cast<size_t>(bytes)
                                : sizeof(buffer);
        const size_t got = std::fread(buffer, 1, want, in);
        if (got == 0 || std::fwrite(buffer, 1, got, out) != got) {
            return false;
        }
        bytes -= static_cast<long long>(got);
    }
    return true;
}

} // namespace detail

inline Result Rotate(const char* current, const char* previous, const char* staging,
                     long long capBytes = kPreviousLogCapBytes, Ops ops = Ops{}) {
    Result result;
    if (capBytes < 512) {
        return detail::Fail(result, "cap", EINVAL);
    }
    struct stat currentStat {};
    if (::stat(current, &currentStat) != 0) {
        const int error = errno;
        if (error == ENOENT) {
            result.outcome = Outcome::NoCurrent;
            return result;
        }
        return detail::Fail(result, "stat current", error);
    }
    if (!S_ISREG(currentStat.st_mode)) {
        return detail::Fail(result, "stat current", EINVAL);
    }
    result.currentBytes = static_cast<long long>(currentStat.st_size);
    if (result.currentBytes == 0) {
        result.outcome = Outcome::EmptyCurrent;
        return result;
    }

    const bool truncated = result.currentBytes > capBytes;
    result.previousBytes = truncated ? capBytes : result.currentBytes;

    std::FILE* in = std::fopen(current, "rb");
    if (in == nullptr) {
        return detail::Fail(result, "open current", errno);
    }
    std::FILE* out = std::fopen(staging, "wb");
    if (out == nullptr) {
        const int error = errno;
        std::fclose(in);
        return detail::Fail(result, "open staging", error);
    }

    bool staged = false;
    if (!truncated) {
        staged = detail::CopyExact(in, out, result.currentBytes);
    } else {
        const long long head = capBytes / 4 < kKeptHeadBytes ? capBytes / 4 : kKeptHeadBytes;
        // Fixed-width count, so the marker length does not depend on the number it carries and the
        // tail can be sized to land the file exactly on the cap.
        char marker[160];
        const int markerBytes = std::snprintf(
            marker, sizeof(marker),
            "\n[switch] stderr.prev.log capped: %20lld bytes omitted from the middle of the log\n",
            0LL);
        const long long tail = capBytes - head - markerBytes;
        std::snprintf(marker, sizeof(marker),
                      "\n[switch] stderr.prev.log capped: %20lld bytes omitted from the middle of the log\n",
                      result.currentBytes - head - tail);
        staged = markerBytes > 0 && tail > 0 && detail::CopyExact(in, out, head) &&
                 std::fwrite(marker, 1, static_cast<size_t>(markerBytes), out) ==
                     static_cast<size_t>(markerBytes) &&
                 std::fseek(in, static_cast<long>(result.currentBytes - tail), SEEK_SET) == 0 &&
                 detail::CopyExact(in, out, tail);
    }
    const int copyError = errno;
    std::fclose(in);
    if (std::fflush(out) != 0) {
        const int error = errno;
        std::fclose(out);
        return detail::Fail(result, "write staging", error);
    }
    if (std::fclose(out) != 0) {
        return detail::Fail(result, "write staging", errno);
    }
    if (!staged) {
        return detail::Fail(result, "copy staging", copyError);
    }
    struct stat stagingStat {};
    if (::stat(staging, &stagingStat) != 0 ||
        static_cast<long long>(stagingStat.st_size) != result.previousBytes) {
        return detail::Fail(result, "verify staging", errno);
    }

    // A verified copy of the current log now exists, so the old previous log can go.
    struct stat previousStat {};
    if (::stat(previous, &previousStat) == 0) {
        if (ops.removeFile(previous) != 0) {
            return detail::Fail(result, "remove previous", errno);
        }
    } else if (errno != ENOENT) {
        return detail::Fail(result, "stat previous", errno);
    }
    if (ops.renameFile(staging, previous) != 0) {
        return detail::Fail(result, "rename staging", errno);
    }
    result.outcome = truncated ? Outcome::RotatedTruncated : Outcome::Rotated;
    return result;
}

} // namespace SpmStderrRotation
