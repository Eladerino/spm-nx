// Host test for gpu_fresh.h: g++ -std=c++20 -I switch/include switch/tests/gpu_fresh_test.cpp
#include "gpu_fresh.h"

#include <cmath>
#include <cstdio>

static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

int main() {
    using namespace swdk::gf15;
    CHECK(tex_class("EFB color") == TexClass::kEfbColor);
    CHECK(tex_class("Depth texture") == TexClass::kEfbDepth);
    CHECK(tex_class("Render texture") == TexClass::kOther);
    CHECK(tex_class("Offscreen Color") == TexClass::kOther);
    CHECK(tex_class("Offscreen Depth") == TexClass::kOther);
    CHECK(tex_class("Display Copy") == TexClass::kOther);
    CHECK(tex_class(nullptr) == TexClass::kOther);
    CHECK(tex_class("") == TexClass::kOther);

    RtFacts c{TexClass::kEfbColor, true, false, true, true, false, false, 1, 1, 1};
    CHECK(rt_compress(c));
    RtFacts f = c; f.colorToggle = false; CHECK(!rt_compress(f));
    f = c; f.depthFormat = true; CHECK(!rt_compress(f));
    f = c; f.renderAttachment = false; CHECK(!rt_compress(f));
    f = c; f.canRender = false; CHECK(!rt_compress(f));
    f = c; f.is3d = true; CHECK(!rt_compress(f));
    f = c; f.mips = 2; CHECK(!rt_compress(f));
    f = c; f.layers = 2; CHECK(!rt_compress(f));
    f = c; f.sampleCount = 4; CHECK(!rt_compress(f));
    f = c; f.cls = TexClass::kOther; f.depthToggle = true; CHECK(!rt_compress(f));

    RtFacts d{TexClass::kEfbDepth, false, true, true, true, true, false, 1, 1, 1};
    CHECK(rt_compress(d));
    f = d; f.depthToggle = false; f.colorToggle = true; CHECK(!rt_compress(f));
    f = d; f.depthFormat = false; CHECK(!rt_compress(f));
    f = d; f.sampleCount = 2; CHECK(!rt_compress(f));

    CHECK(copy_refused(true, true));
    CHECK(!copy_refused(true, false));
    CHECK(!copy_refused(false, true));

    DynCache<float, 6> vp;
    const float a[6] = {0, 0, 1280, 720, 0, 1};
    CHECK(!vp.already(a));       // first emit
    CHECK(vp.already(a));        // exact repeat skips
    const float b[6] = {0, 0, 640, 720, 0, 1};
    CHECK(!vp.already(b));
    CHECK(!vp.already(a));       // changed back is a real emit
    const float neg[6] = {-0.0f, 0, 1280, 720, 0, 1};
    CHECK(!vp.already(neg));     // -0.0 is different bits
    vp.reset();
    CHECK(!vp.already(neg));
    DynCache<uint32_t, 4> sc;
    const uint32_t s[4] = {0, 0, 1, 1};
    sc.seed(s);
    CHECK(sc.already(s));

    CHECK(copyconv_spec(true, false, true));
    CHECK(!copyconv_spec(true, true, true));
    CHECK(!copyconv_spec(false, false, true));
    CHECK(!copyconv_spec(true, false, false));

    std::printf(fails ? "GPU-FRESH-TEST FAIL %d\n" : "GPU-FRESH-TEST PASS\n", fails);
    return fails != 0;
}
