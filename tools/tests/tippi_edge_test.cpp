// How far out Tippi can choose a target on a wide picture (runtime/include/tippi_edge.h).
#include "tippi_edge.h"

#include <cstdio>
#include <initializer_list>
#include <limits>

using namespace TippiEdge;

static int g_checks = 0, g_failed = 0;
static void expect(bool ok, const char* what, float a = 0.f, float b = 0.f) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    std::printf("FAILED %s (%g, %g)\n", what, a, b);
}

constexpr float kHeight = 480.f, kWidth = 480.f * 1.6888f;
constexpr float kPhone = (19.5f / 9.f) / (16.f / 9.f);
constexpr float kScreen = 0.5275f;  // a 16:9 picture's edge, of the view

// A pointer at (x, y) of the view, with a 60 wide target under it.
static Look at(float x, float y = 0.f) {
    Look l{};
    l.kind = 0, l.id = 7, l.pointers = 2;
    l.width = kWidth, l.height = kHeight;
    l.x = x * kWidth, l.y = y * kHeight;
    l.left = l.x - 30.f, l.right = l.x + 30.f, l.top = l.y - 30.f, l.bottom = l.y + 30.f;
    return l;
}

int main() {
    // At 16:9 and narrower the answer stays the game's own, wherever the pointer is.
    for (float edge : {1.f, 0.75f, 0.f, std::numeric_limits<float>::quiet_NaN()})
        for (float x = -1.f; x <= 1.f; x += 0.01f) expect(!Past(at(x), edge), "16:9 and 4:3 change nothing", x, edge);

    // The two places of the PC run: inside at 0.4853, refused at 0.5697.
    expect(On(at(0.4853f), kHalf) && !On(at(0.5697f), kHalf), "the game's own limit");
    for (float side : {-1.f, 1.f}) {
        expect(!Past(at(side * 0.4853f), kPhone), "the game answers inside its limit itself");
        expect(Past(at(side * 0.5f), kPhone), "the game's limit belongs to the wider one");
        expect(Past(at(side * 0.5697f), kPhone), "19.5:9 takes a target past 16:9's edge");
        expect(Past(at(side * 0.608f), kPhone), "and further out");
        expect(!Past(at(side * 0.61f), kPhone), "up to the limit");
    }
    // As far across the real picture as the game goes across a 16:9 one, and never past a caller's limit.
    for (float edge = 1.f; edge < 2.5f; edge += 0.01f) {
        const float limit = Limit(edge);
        if (edge <= kWidest) expect(std::fabs(limit / (kScreen * edge) - kHalf / kScreen) < 1e-5f, "the same share of the picture", edge, limit);
        expect(limit >= kHalf && limit <= 0.7f, "inside the caller's own limits", edge, limit);
    }

    // Down stays the game's: at no width does the wider answer reach past it.
    for (float y = -0.7f; y <= 0.7f; y += 0.01f)
        expect(Past(at(0.55f, y), kPhone) == (std::fabs(y * kHeight) < kHeight * 0.5f), "down is the game's", y);

    // The rest of the game's test still has its say.
    Look l = at(0.55f);
    l.kind = -1;
    expect(!Past(l, kPhone), "no target");
    l = at(0.55f), l.id = 0;
    expect(!Past(l, kPhone), "no target's number");
    for (int pointers : {-2, 0, 1, 2, 4}) l = at(0.55f), l.pointers = int8_t(pointers), expect(Past(l, kPhone) == (pointers > 1), "the pointer is good", float(pointers));
    for (float off = 0.f; off < 200.f; off += 1.f) {
        l = at(0.55f), l.left += off, l.right += off;
        expect(Past(l, kPhone) == (off < kNear), "near a small target", off);
        l = at(0.55f), l.left -= 400.f, l.right += off - 30.f;  // a wide one, its middle far away
        expect(Past(l, kPhone) == (l.x <= l.right), "on a big target", off);
    }
    // Inside the game's limit the whole test is the game's: its own no is never turned.
    l = at(0.3f), l.left += 500.f, l.right += 500.f;
    expect(!Past(l, kPhone), "a no inside the limit stays");
    l = at(std::numeric_limits<float>::quiet_NaN());
    expect(!Past(l, kPhone), "no number, no target");

    std::printf("tippi_edge: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
