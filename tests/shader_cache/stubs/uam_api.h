#pragma once
// Host-test stand-in for switch/uam/uam_api.h: nothing compiles here.
#include <cstdint>
#include <string>
#include <vector>

namespace uam {
enum class Stage { Vertex, TessCtrl, TessEval, Geometry, Fragment, Compute };
struct Result {
    bool ok = false;
    std::vector<uint8_t> dksh;
    std::string log;
};
inline void init(bool = true) {}
inline Result compile(Stage, const char*) { return {}; }
}  // namespace uam
