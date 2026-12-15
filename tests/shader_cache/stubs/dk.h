#pragma once
// Host-test stand-in for switch/deko/dk.h: only the types shaders.cpp
// touches, with the same shapes (ShaderStage/SlotBinding mirror
// shader_translate.h). No deko3d, no GPU: code_load is defined by the test.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace swdk {

enum class ShaderStage : uint8_t { Vertex = 0, Fragment = 4, Compute = 5 };
constexpr uint32_t kTranslateRevision = 2;

struct SlotBinding {
    enum class Kind : uint8_t { Uniform, Storage, Sampler };
    Kind kind = Kind::Uniform;
    uint8_t slot = 0;
    uint8_t group = 0;
    uint8_t binding = 0;
    uint16_t samplerGroup = 0;
    uint8_t samplerBinding = 0;
};

struct TranslateResult {
    bool ok = false;
    std::string glsl;
    std::string error;
    std::vector<SlotBinding> bindings;
    uint32_t workgroup[3] = {1, 1, 1};
};
inline void translate_init() {}
inline TranslateResult wgsl_to_glsl(const std::string&, const std::string&, ShaderStage) {
    TranslateResult t;
    t.error = "host test stub";
    return t;
}

struct DkShader {
    uint32_t size = 0;
};
bool code_load(DkShader& shader, const void* dksh, uint32_t size, const char* name);
inline uint32_t code_used() { return 0; }

struct CompiledStage {
    DkShader shader{};
    std::vector<SlotBinding> bindings;
    uint32_t workgroup[3] = {1, 1, 1};
};
const CompiledStage* compile_stage(const std::string& wgsl, const std::string& entryPoint, ShaderStage stage);
void shaders_init();
struct ShaderStats {
    uint64_t fromFile = 0, compiled = 0, failed = 0, compileNs = 0, compileMaxNs = 0;
};
ShaderStats shader_stats();

void dklog(const char* format, ...) __attribute__((format(printf, 1, 2)));

struct Diag {
    std::atomic<bool> shaderDump = false;
};
extern Diag g_diag;

inline uint64_t now_ns() {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count());
}

}  // namespace swdk
