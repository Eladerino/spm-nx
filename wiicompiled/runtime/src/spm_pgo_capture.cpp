// The Android profile-recording build (tools/android/pipeline.py --pgo-capture; MKW_PGO_CAPTURE).
// Every function counts what it runs, and this writes the counts so far to
// <data folder>/pgo/spm-<start time>.profraw once a minute. The phone may end the app at any time once
// it is out of sight, so nothing waits for a clean exit. Each file holds its whole session: a session
// that is written twice replaces its own file. The Switch's own writer is switch/source/pgo_instr_switch.c;
// here the NDK's profile runtime does the writing.
#if defined(MKW_PGO_CAPTURE)

#include "runtime_log.h"

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <string>
#include <thread>

extern "C" {
void __llvm_profile_set_filename(const char* name);
int __llvm_profile_write_file(void);
}

void SpmPgoCaptureStart() {
    std::thread([] {
        namespace fs = std::filesystem;
        const char* data = std::getenv("WIICOMPILED_DATA_DIR");
        const fs::path folder = fs::path(data && *data ? data : ".") / "pgo";
        std::error_code error;
        fs::create_directories(folder, error);
        const fs::path done = folder / ("spm-" + std::to_string(std::time(nullptr)) + ".profraw");
        // (kept for the process's life: the profile runtime holds on to the name, and writes once more at exit)
        static std::string partial;
        partial = done.string() + ".tmp";
        __llvm_profile_set_filename(partial.c_str());
        RT_LOGF(RT_TAG_RUNTIME, "[pgo] recording build: slower than a normal one; counts go to %s\n", done.string().c_str());
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(60));
            const auto start = std::chrono::steady_clock::now();
            const bool ok = __llvm_profile_write_file() == 0;
            if (ok) fs::rename(partial, done, error);
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
            RT_LOGF(RT_TAG_RUNTIME, "[pgo] %s in %lld ms\n", ok && !error ? "wrote the counts" : "FAILED to write the counts",
                    static_cast<long long>(ms));
        }
    }).detach();
}

#endif
