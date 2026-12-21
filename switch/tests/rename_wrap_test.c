// Host test for the Switch rename wrapper (switch/runtime/horizon_unistd.c).
// __real_rename stands in for Horizon's: it refuses an existing destination, and
// a countdown can make one call fail outright, which is the case that used to lose
// the save. Build and run from the repo root:
//   cc -std=gnu11 -Wall -Wextra switch/tests/rename_wrap_test.c switch/runtime/horizon_unistd.c -o /tmp/rename-wrap-test && /tmp/rename-wrap-test
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int __wrap_rename(const char* from, const char* to);

static int g_failCall = -1;  // which __real_rename call (0-based) fails with EIO; -1 for none
static int g_calls = 0;
static int g_failures = 0;

int __real_rename(const char* from, const char* to)
{
    const int call = g_calls++;
    if (call == g_failCall) {
        errno = EIO;
        return -1;
    }
    struct stat st;
    if (stat(to, &st) == 0) {
        errno = EEXIST;  // Horizon: the path already exists
        return -1;
    }
    return rename(from, to);
}

static void Check(int ok, const char* what)
{
    if (!ok) {
        printf("FAIL: %s\n", what);
        ++g_failures;
    }
}

static void Put(const char* path, const char* text)
{
    FILE* f = fopen(path, "wb");
    fputs(text, f);
    fclose(f);
}

static int Has(const char* path, const char* text)
{
    char buf[64] = {0};
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    const size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = '\0';
    return strcmp(buf, text) == 0;
}

static int Exists(const char* path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

int main(void)
{
    char dir[] = "/tmp/rename-wrap-XXXXXX";
    if (!mkdtemp(dir)) return 2;
    char save[128], temp[128], aside[128];
    snprintf(save, sizeof save, "%s/save.dat", dir);
    snprintf(temp, sizeof temp, "%s/save.dat.nandsafe.tmp", dir);
    snprintf(aside, sizeof aside, "%s/save.dat.rename-old", dir);

    // 1. Replace over an existing save: the new data lands, nothing is left beside it.
    Put(save, "old");
    Put(temp, "new");
    g_calls = 0;
    g_failCall = -1;
    Check(__wrap_rename(temp, save) == 0, "replace succeeds");
    Check(Has(save, "new"), "replace: save holds the new data");
    Check(!Exists(temp), "replace: temp is gone");
    Check(!Exists(aside), "replace: no aside file left");

    // 2. The second rename (temp -> save) fails: the old save is moved back.
    Put(save, "old");
    Put(temp, "new");
    g_calls = 0;
    g_failCall = 2;  // 0 plain try, 1 save -> aside, 2 temp -> save
    Check(__wrap_rename(temp, save) == -1, "failed replace reports failure");
    Check(errno == EIO, "failed replace keeps the rename's errno");
    Check(Has(save, "old"), "failed replace: the old save is back");
    Check(Has(temp, "new"), "failed replace: temp untouched");
    Check(!Exists(aside), "failed replace: no aside file left");

    // 3. Moving the old save aside fails: nothing changes.
    g_calls = 0;
    g_failCall = 1;
    Check(__wrap_rename(temp, save) == -1, "failed move-aside reports failure");
    Check(Has(save, "old"), "failed move-aside: the save is untouched");
    Check(Has(temp, "new"), "failed move-aside: temp untouched");

    // 4. A leftover aside file from a killed run does not block the next save.
    Put(aside, "older");
    g_calls = 0;
    g_failCall = -1;
    Check(__wrap_rename(temp, save) == 0, "replace with a leftover aside succeeds");
    Check(Has(save, "new"), "leftover aside: save holds the new data");
    Check(!Exists(aside), "leftover aside: cleared");

    // 5. A plain rename to a free name never touches anything else.
    char fresh[128];
    snprintf(fresh, sizeof fresh, "%s/fresh.dat", dir);
    Put(temp, "x");
    g_calls = 0;
    Check(__wrap_rename(temp, fresh) == 0 && g_calls == 1, "rename to a free name is one call");

    unlink(save);
    unlink(fresh);
    rmdir(dir);
    if (g_failures == 0) printf("rename wrap: all checks pass\n");
    return g_failures == 0 ? 0 : 1;
}
