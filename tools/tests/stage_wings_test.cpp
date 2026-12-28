// Actors waiting past the 4:3 edge stay out of a wider picture (runtime/include/stage_wings.h).
#include "stage_wings.h"

#include <cstdio>
#include <initializer_list>

using namespace StageWings;

static int g_checks = 0, g_failed = 0;
static void expect(bool ok, const char* what, float edge) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    std::printf("FAILED %s, picture edge %.3f\n", what, edge);
}

static void check(float edge) {
    expect(Draw(0.f, edge) == 0.f && Draw(0.7f, edge) == 0.7f && Draw(-0.75f, edge) == -0.75f, "on stage: left alone", edge);
    const float parked = kStageEdge + kActorHalf;
    expect(Draw(parked, edge) - kActorHalf >= edge - 1e-4f, "waiting on the right: out of the picture", edge);
    expect(Draw(-parked, edge) + kActorHalf <= -edge + 1e-4f, "waiting on the left: out of the picture", edge);
    bool grows = true, smooth = true;
    for (float x = 0.f; x < 2.f; x += 0.001f) {
        const float step = Draw(x + 0.001f, edge) - Draw(x, edge);
        grows &= step > 0.f;
        smooth &= step < 0.008f;
    }
    expect(grows, "never passes another actor", edge);
    expect(smooth, "walks in without a jump", edge);

    Stage stage;
    stage.Map();
    for (int i = 0; i < 30; ++i) stage.Frame(true);
    expect(stage.Offset(1, 0.9f, edge) == 0.f, "a villager at the side, in play", edge);
    stage.Frame(false);
    expect(stage.Offset(1, 0.9f, edge) == 0.f, "the same villager, in a talk", edge);
    expect(stage.Offset(2, 0.9f, edge) > 0.f, "someone new past the edge, in a scene", edge);
    expect(stage.Offset(2, 0.5f, edge) == 0.f, "once on stage", edge);
    float last = stage.Offset(2, 0.9f, edge);
    bool eases = true;
    for (uint32_t i = 0; i < Stage::kEaseFrames; ++i) {
        stage.Frame(true);
        const float now = stage.Offset(2, 0.9f, edge);
        eases &= now < last;
        last = now;
    }
    expect(eases && last == 0.f, "eases back when the scene ends", edge);
    expect(stage.Offset(Stage::kActors, 0.9f, edge) == 0.f, "an unknown actor", edge);
}

int main() {
    for (const float edge : {1.f, 1.125f, 1.219f, 1.344f}) check(edge);
    std::printf("stage_wings: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
