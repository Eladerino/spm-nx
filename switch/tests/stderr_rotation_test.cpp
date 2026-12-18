// Host test for the stderr.prev.log rotation guard (switch/include/spm_stderr_rotation.h).
// Real files in a temporary directory; the rename and remove failure paths are injected.
//   c++ -std=c++17 -Wall -Wextra switch/tests/stderr_rotation_test.cpp -o /tmp/stderr-rotation-test
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include "../include/spm_stderr_rotation.h"

namespace {
using namespace SpmStderrRotation;

int failures = 0;
void Check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

std::string g_dir;
std::string Path(const char* name) { return g_dir + "/" + name; }

bool Exists(const std::string& path) {
    struct stat st {};
    return ::stat(path.c_str(), &st) == 0;
}

void Write(const std::string& path, const std::string& data) {
    std::FILE* file = std::fopen(path.c_str(), "wb");
    Check(file != nullptr, "test write opens");
    if (file == nullptr) return;
    Check(std::fwrite(data.data(), 1, data.size(), file) == data.size(), "test write whole");
    std::fclose(file);
}

std::string Read(const std::string& path) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) return "<missing>";
    std::string data;
    char buffer[4096];
    size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof(buffer), file)) > 0) data.append(buffer, got);
    std::fclose(file);
    return data;
}

void Clear() {
    std::remove(Path("stderr.log").c_str());
    std::remove(Path("stderr.prev.log").c_str());
    std::remove(Path("stderr.prev.tmp").c_str());
    ::rmdir(Path("stderr.log").c_str());
}

Result Run(long long cap = kPreviousLogCapBytes, Ops ops = Ops{}) {
    return Rotate(Path("stderr.log").c_str(), Path("stderr.prev.log").c_str(),
                  Path("stderr.prev.tmp").c_str(), cap, ops);
}

int FailRename(const char*, const char*) {
    errno = EIO;
    return -1;
}
int FailRemove(const char*) {
    errno = EACCES;
    return -1;
}

// Distinct bytes by position, so head/tail checks cannot pass on a repeated filler.
std::string Pattern(size_t bytes) {
    std::string data(bytes, '\0');
    for (size_t i = 0; i < bytes; ++i) data[i] = static_cast<char>('!' + (i * 7 + i / 251) % 90);
    return data;
}
} // namespace

int main() {
    char dir[] = "/tmp/spm-stderr-rotation-XXXXXX";
    if (::mkdtemp(dir) == nullptr) {
        std::printf("FAIL: mkdtemp\n");
        return 1;
    }
    g_dir = dir;
    const std::string current = Path("stderr.log");
    const std::string previous = Path("stderr.prev.log");
    const std::string staging = Path("stderr.prev.tmp");

    // Both present: previous becomes the old current whole, current is left whole for the
    // caller to truncate only now that rotation succeeded, staging is gone.
    Clear();
    Write(current, "run two\nlast line\n");
    Write(previous, "run one\n");
    Result r = Run();
    Check(r.outcome == Outcome::Rotated, "both present rotates");
    Check(Read(previous) == "run two\nlast line\n", "both present previous is old current");
    Check(Read(current) == "run two\nlast line\n", "both present current untouched by rotation");
    Check(!Exists(staging), "both present staging renamed away");

    // Current missing: the previous log must survive untouched (the audit flaw).
    Clear();
    Write(previous, "the run that crashed\n");
    r = Run();
    Check(r.outcome == Outcome::NoCurrent, "missing current reported");
    Check(Read(previous) == "the run that crashed\n", "missing current keeps previous");
    Check(!Exists(staging), "missing current stages nothing");

    // Neither present, and empty current: nothing invented, previous kept.
    Clear();
    r = Run();
    Check(r.outcome == Outcome::NoCurrent && !Exists(previous), "neither present is a first run");
    Write(current, "");
    Write(previous, "older but real\n");
    r = Run();
    Check(r.outcome == Outcome::EmptyCurrent, "empty current reported");
    Check(Read(previous) == "older but real\n", "empty current keeps previous");

    // Previous missing, and a leftover staging file from an interrupted boot.
    Clear();
    Write(current, "only run\n");
    Write(staging, "stale staging junk that must not survive\n");
    r = Run();
    Check(r.outcome == Outcome::Rotated, "missing previous rotates");
    Check(Read(previous) == "only run\n", "missing previous gets current, not stale staging");

    // Rename failure: Failed (so the caller appends), current whole, and the verified staging
    // copy still beside it. Never both logs lost.
    Clear();
    Write(current, "current survives\n");
    Write(previous, "old previous\n");
    Ops renameFails;
    renameFails.renameFile = &FailRename;
    r = Run(kPreviousLogCapBytes, renameFails);
    Check(r.FailedToRotate() && std::string(r.stage) == "rename staging" && r.error == EIO,
          "rename failure reported with stage and errno");
    Check(Read(current) == "current survives\n", "rename failure keeps current whole");
    Check(Read(staging) == "current survives\n", "rename failure keeps verified staging copy");

    // Remove failure: both logs whole.
    Clear();
    Write(current, "current two\n");
    Write(previous, "previous one\n");
    Ops removeFails;
    removeFails.removeFile = &FailRemove;
    r = Run(kPreviousLogCapBytes, removeFails);
    Check(r.FailedToRotate() && std::string(r.stage) == "remove previous" && r.error == EACCES,
          "remove failure reported with stage and errno");
    Check(Read(current) == "current two\n" && Read(previous) == "previous one\n",
          "remove failure keeps both logs");

    // Current is not a regular file: fail safe, previous untouched.
    Clear();
    ::mkdir(current.c_str(), 0777);
    Write(previous, "still here\n");
    r = Run();
    Check(r.FailedToRotate(), "directory current fails safe");
    Check(Read(previous) == "still here\n", "directory current keeps previous");

    // Exact cap is not truncated; one byte over is.
    Clear();
    Write(current, Pattern(1024));
    r = Run(1024);
    Check(r.outcome == Outcome::Rotated && Read(previous) == Pattern(1024), "exact cap whole");
    Clear();
    Write(current, Pattern(1025));
    r = Run(1024);
    Check(r.outcome == Outcome::RotatedTruncated && Read(previous).size() == 1024,
          "one byte over cap truncated to cap");

    // Oversize: exactly the cap, real head, marker naming the omission, real tail.
    Clear();
    const std::string big = Pattern(100000);
    Write(current, big);
    Write(previous, "old\n");
    r = Run(1024);
    const std::string kept = Read(previous);
    Check(r.outcome == Outcome::RotatedTruncated, "oversize rotates truncated");
    Check(r.currentBytes == 100000 && r.previousBytes == 1024, "oversize sizes reported");
    Check(kept.size() == 1024, "oversize previous is exactly the cap");
    Check(kept.compare(0, 256, big, 0, 256) == 0, "oversize head is the log head");
    const size_t marker = kept.find("[switch] stderr.prev.log capped:");
    Check(marker == 257, "oversize marker after head");
    const size_t tailStart = kept.find('\n', marker) + 1;
    const size_t tailBytes = kept.size() - tailStart;
    Check(kept.compare(tailStart, tailBytes, big, big.size() - tailBytes, tailBytes) == 0,
          "oversize tail is the log tail");
    char omitted[64];
    std::snprintf(omitted, sizeof(omitted), "%20lld",
                  static_cast<long long>(big.size() - 256 - tailBytes));
    Check(kept.find(omitted) != std::string::npos, "oversize marker counts the omitted bytes");
    Check(Read(current) == big, "oversize current untouched by rotation");

    // Production cap sanity.
    Check(kPreviousLogCapBytes == 16LL * 1024 * 1024, "production cap is 16 MiB");

    Clear();
    ::rmdir(g_dir.c_str());
    if (failures == 0) std::printf("stderr rotation test: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
