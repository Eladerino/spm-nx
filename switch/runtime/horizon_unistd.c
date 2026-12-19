// POSIX calls newlib declares but libnx does not provide, or provides only as ENOSYS stubs.
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

// Horizon has no pipes. The runtime's process transcript (main.cpp) pipes stdout and stderr through
// a thread into console.log; when pipe() fails it puts the streams back and carries on, so stderr
// keeps going to UserData/Logs/stderr.log (source/spm_switch_init.cpp).
int pipe(int fds[2])
{
    (void)fds;
    errno = ENOSYS;
    return -1;
}

// The SD card has no permission bits, and libnx's fsdev chmod and fchmod fail with ENOSYS. libstdc++'s
// std::filesystem::copy_file calls fchmod on the new file to give it the source's mode and fails when
// that does, so every copy failed: the managed NAND's first-run WC24 files (nand_path.h) could not be
// created and the game stopped in NANDInit. Changing nothing is the right answer here, so these
// report success for a file or descriptor that exists.
int fchmod(int fd, mode_t mode)
{
    (void)mode;
    struct stat st;
    return fstat(fd, &st);
}

int chmod(const char* path, mode_t mode)
{
    (void)mode;
    struct stat st;
    return stat(path, &st);
}

// POSIX rename replaces an existing destination; Horizon's file system refuses it (the path already
// exists), so libnx's rename fails. The runtime saves through a temporary file renamed over the old
// one (hle/storage/nand_async.cpp AtomicReplaceHostFile), and NANDCreate makes the save file before
// the first write, so every save failed with "rename(... .nandsafe.tmp -> ...) failed" (boot 9). The
// NRO links with -Wl,--wrap=rename (cmake/SpmSwitch.cmake): when the plain rename fails and both
// paths are regular files, the old destination is moved aside, the rename is tried again, and the
// old file is deleted only once the new one is in place.
//
// Moving aside rather than deleting first matters because the temporary file does not survive a
// failure on its own: the next write open of that save calls DiscardStaleSafeTemp, which deletes
// it as scratch from a dead run. Deleting the old save first and then failing the second rename
// therefore lost both copies. Now a failed second rename moves the old file back. A kill between
// the steps can still leave the save missing, with the new data in the temporary file and the old
// in "<save>.rename-old"; that name is longer than a NAND name can be, so the game's directory
// listings never show it (hle/storage/nand_isfs.cpp).
int __real_rename(const char* from, const char* to);

int __wrap_rename(const char* from, const char* to)
{
    if (__real_rename(from, to) == 0)
        return 0;
    const int err = errno;
    struct stat source;
    struct stat target;
    if (stat(from, &source) != 0 || !S_ISREG(source.st_mode) || stat(to, &target) != 0 ||
        !S_ISREG(target.st_mode)) {
        errno = err;
        return -1;
    }
    char aside[1024];
    const int n = snprintf(aside, sizeof aside, "%s.rename-old", to);
    if (n < 0 || (size_t)n >= sizeof aside) {
        errno = ENAMETOOLONG;
        return -1;
    }
    // A leftover from a run killed between the steps below. The destination exists (checked
    // above), so the leftover is older than it and would only make the next rename refuse.
    unlink(aside);
    if (__real_rename(to, aside) != 0)
        return -1;
    if (__real_rename(from, to) != 0) {
        const int renameErr = errno;
        __real_rename(aside, to);
        errno = renameErr;
        return -1;
    }
    unlink(aside);
    return 0;
}
