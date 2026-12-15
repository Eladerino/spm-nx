// Host tests for the shader cache file in switch/deko/shaders.cpp, above
// all the broken-tail cut: a record cut short by a crash, a power-off or a
// full card must not sit in front of every later append for good.
//
// run_tests.sh copies the REAL shaders.cpp beside this file's build dir,
// rewrites only its three SD-card paths to the temp dir, and this file
// includes that copy, so append_record / write_header / read_cache_file
// under test are the shipped ones. The GPU and the compiler are stubs
// (stubs/): code_load accepts any non-empty DKSH, nothing translates.
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include "shaders_under_test.cpp"

namespace swdk {
Diag g_diag;
bool code_load(DkShader& shader, const void*, uint32_t size, const char*) {
    shader.size = size;
    return size > 0;
}
void dklog(const char* format, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, format);
    vsnprintf(buf, sizeof buf, format, ap);
    va_end(ap);
    std::fprintf(stderr, "  dklog: %s\n", buf);
}
}  // namespace swdk

using namespace swdk;

static int g_pass = 0, g_fail = 0;
static void check(bool cond, const char* what, int line) {
    if (cond) ++g_pass;
    else {
        ++g_fail;
        std::printf("FAIL (line %d): %s\n", line, what);
    }
}
#define CHECK(cond) check((cond), #cond, __LINE__)

static std::vector<uint8_t> slurp() {
    std::vector<uint8_t> out;
    if (FILE* f = fopen(kCachePath, "rb")) {
        uint8_t buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
        fclose(f);
    }
    return out;
}
static void dump(const std::vector<uint8_t>& data) {
    FILE* f = fopen(kCachePath, "wb");
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
}
static void append_bytes(const std::vector<uint8_t>& data) {
    FILE* f = fopen(kCachePath, "ab");
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
}
// One boot: the registry starts empty, as it does in a fresh process.
static void boot() {
    g_entries.clear();
    g_stats = ShaderStats{};
    read_cache_file();
}
static void fresh() {
    remove(kCachePath);
    g_entries.clear();
    g_stats = ShaderStats{};
    write_header();
}
static void record(uint64_t key) {
    CompiledStage cs;
    SlotBinding b;
    b.kind = SlotBinding::Kind::Sampler;
    b.slot = 3;
    b.group = 1;
    b.binding = 2;
    cs.bindings.push_back(b);
    append_record(key, ShaderStage::Fragment, cs, std::vector<uint8_t>(64, uint8_t(key)));
}
static bool has(uint64_t key) { return g_entries.count(key) != 0; }

int main() {
    // A clean file is left byte for byte alone.
    fresh();
    record(11);
    record(22);
    const std::vector<uint8_t> clean = slurp();
    boot();
    CHECK(has(11) && has(22));
    CHECK(g_stats.fromFile == 2);
    CHECK(slurp() == clean);

    // Junk shorter than a record header: cut off, and the next append is
    // read again on the boot after (the whole point of the cut).
    append_bytes({1, 2, 3, 4, 5});
    boot();
    CHECK(has(11) && has(22));
    CHECK(slurp() == clean);
    record(33);
    boot();
    CHECK(has(11) && has(22) && has(33));
    CHECK(g_stats.fromFile == 3);

    // A record cut short mid-payload (crash during the append).
    fresh();
    record(11);
    const std::vector<uint8_t> one = slurp();
    record(22);
    std::vector<uint8_t> torn = slurp();
    torn.resize(torn.size() - 20);
    dump(torn);
    boot();
    CHECK(has(11) && !has(22));
    CHECK(slurp() == one);
    record(22);  // compiled again this run, appended where the tear was
    boot();
    CHECK(has(11) && has(22));

    // A header claiming a huge payload is a broken tail, not a read past
    // the end.
    fresh();
    record(11);
    std::vector<uint8_t> huge = slurp();
    const std::vector<uint8_t> good = huge;
    uint32_t magic = kRecordMagic, len = 0xFFFFFFFFu, crc = 0;
    for (uint32_t v : {magic, len, crc}) {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(&v);
        huge.insert(huge.end(), p, p + 4);
    }
    dump(huge);
    boot();
    CHECK(has(11));
    CHECK(slurp() == good);

    // Bad magic in front of a whole record: everything from the junk on is
    // cut, the record after it included. That shader recompiles once;
    // before the cut it recompiled on every boot and the file only grew.
    fresh();
    record(11);
    const std::vector<uint8_t> before_junk = slurp();
    append_bytes(std::vector<uint8_t>(16, 0xAB));
    record(22);
    boot();
    CHECK(has(11) && !has(22));
    CHECK(slurp() == before_junk);

    // A whole record with a bad CRC in the middle is skipped, not a tail:
    // the records after it still load and the file is not rewritten.
    fresh();
    record(11);
    record(22);
    record(33);
    std::vector<uint8_t> corrupt = slurp();
    corrupt[one.size() + 12 + 30] ^= 0xFF;  // inside the second record's payload
    dump(corrupt);
    boot();
    CHECK(has(11) && !has(22) && has(33));
    CHECK(g_stats.fromFile == 2);
    CHECK(slurp() == corrupt);

    // Junk straight after the header cuts back to the header.
    fresh();
    append_bytes(std::vector<uint8_t>(40, 0x5A));
    boot();
    CHECK(g_entries.empty());
    CHECK(slurp().size() == 16);
    record(11);
    boot();
    CHECK(has(11));

    // A cache that cannot be rewritten (read-only here; a full or failing
    // card on the console) still loads its good records this boot and is
    // left as it was, rather than being emptied.
    if (getuid() != 0) {
        fresh();
        record(11);
        append_bytes({9, 9, 9});
        const std::vector<uint8_t> stuck = slurp();
        chmod(kCachePath, 0444);
        boot();
        CHECK(has(11));
        CHECK(slurp() == stuck);
        chmod(kCachePath, 0644);
    }

    std::printf("SHADER CACHE: %d/%d passed\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}
