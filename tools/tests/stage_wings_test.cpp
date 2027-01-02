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

constexpr bool kPlay = true, kScene = false;
constexpr float kParked = kStageEdge + kActorHalf;

static void draw(float edge) {
    expect(Draw(0.f, edge) == 0.f && Draw(0.7f, edge) == 0.7f && Draw(-0.75f, edge) == -0.75f, "on stage: left alone", edge);
    expect(Draw(kParked, edge) - kActorHalf >= edge - 1e-4f, "waiting on the right: out of the picture", edge);
    expect(Draw(-kParked, edge) + kActorHalf <= -edge + 1e-4f, "waiting on the left: out of the picture", edge);
    expect(Draw(1.03f, edge) - kActorHalf > edge && Draw(-1.03f, edge) + kActorHalf < -edge, "Mario's house, 1.03: out of the picture", edge);
    bool grows = true, smooth = true;
    for (float x = 0.f; x < 2.f; x += 0.001f) {
        const float step = Draw(x + 0.001f, edge) - Draw(x, edge);
        grows &= step > 0.f;
        smooth &= step < 0.008f;
    }
    expect(grows, "never passes another actor", edge);
    expect(smooth, "walks in without a jump", edge);
}

// A stage that has run `frames` frames since the map loaded, with actor 1 drawn at x all along.
static void run(Stage& stage, int frames, bool control, float x, float edge, Camera camera = Camera::Still, bool staged = false) {
    for (int i = 0; i < frames; ++i) {
        stage.Frame(control, staged);
        stage.Offset(1, x, edge, camera);
    }
}

static void who(float edge) {
    {
        Stage s; s.Map();
        run(s, 60, kPlay, 0.9f, edge);
        run(s, 60, kScene, 0.9f, edge);
        expect(s.Offset(1, 0.9f, edge, Camera::Still) == 0.f, "a villager seen in play, then in a talk", edge);
        expect(s.Offset(2, kParked, edge, Camera::Still) + kParked - kActorHalf >= edge - 1e-4f, "someone who turns up mid-scene waits outside", edge);
        s.Frame(kScene, false);
        expect(s.Offset(2, 0.5f, edge, Camera::Still) == 0.f, "once on stage", edge);
        s.Frame(kScene, false);
        expect(s.Offset(2, 0.8f, edge, Camera::Still) > 0.f, "and off again", edge);
    }
    {
        Stage s; s.Map();
        run(s, 600, kScene, 0.9f, edge);
        expect(s.Offset(1, 0.9f, edge, Camera::Still) == 0.f, "a villager there on arrival by a door", edge);
        s.Frame(kScene, false);
        expect(s.Offset(1, -0.9f, edge, Camera::Still) < 0.f, "put on the other side by the scene: waits", edge);
    }
    {
        Stage s; s.Map();
        run(s, 1, kScene, 1.03f, edge, Camera::Still, true);
        expect(1.03f + s.Offset(1, 1.03f, edge, Camera::Still) - kActorHalf > edge, "Mario's house, from the first frame", edge);
    }
    {
        Stage s; s.Map();
        run(s, 60, kScene, 0.f, edge);
        s.Frame(kScene, false);
        expect(s.Offset(3, 0.9f, edge, Camera::Moving) == 0.f, "someone a pan comes to stays put", edge);
        for (int i = 0; i < 90; ++i) { s.Frame(kScene, false); s.Offset(3, 0.9f, edge, Camera::Still); }
        expect(s.Offset(3, 0.9f, edge, Camera::Still) == 0.f, "also once the camera has stopped", edge);
    }
    for (const bool pan : {true, false}) {  // the camera sets off, or the scene ends
        Stage s; s.Map();
        run(s, 60, kScene, 0.f, edge);
        s.Frame(kScene, false);
        float last = s.Offset(2, 0.9f, edge, Camera::Still), biggest = 0.f;
        const float whole = last;
        expect(whole > 0.f, "waits", edge);
        for (uint32_t i = 0; i < Stage::kEaseFrames + 1; ++i) {
            s.Frame(pan ? kScene : kPlay, false);
            const float now = s.Offset(2, 0.9f, edge, pan ? Camera::Moving : Camera::Still);
            biggest = std::fmax(biggest, std::fabs(now - last));
            last = now;
        }
        expect(last == 0.f && biggest < whole * 0.08f, "goes back to its own place without a jump", edge);
        s.Frame(kScene, false);
        expect(s.Offset(2, 0.9f, edge, Camera::Still) == 0.f, "and stays there", edge);
    }
    {
        Stage s; s.Map();
        run(s, 60, kScene, 0.f, edge);
        s.Frame(kScene, false);
        s.Offset(2, edge + 0.3f, edge, Camera::Still);
        s.Frame(kPlay, false);
        expect(s.Offset(2, edge + 0.3f, edge, Camera::Still) == 0.f, "far outside: goes back at once, unseen", edge);
        s.Cut();
        s.Frame(kScene, false);
        expect(s.Offset(1, 0.9f, edge, Camera::Cut) == 0.f, "after a cut, whoever is in the shot stays", edge);
        s.Frame(kScene, false);
        expect(s.Offset(Stage::kActors, 0.9f, edge, Camera::Still) == 0.f, "an unknown actor", edge);
        const float once = s.Offset(4, 0.8f, edge, Camera::Still);
        expect(once == s.Offset(4, 0.8f, edge, Camera::Still), "the same however often it is drawn in a frame", edge);
    }
}

// The circle around Tippi's light, as in the log of Jan 1: 16 pieces that go round it, drawn like actors, while the
// player has no control and the camera stands.
static float ring(Stage& s, float light, float edge, int frame) {
    float most = 0.f;
    for (uint32_t i = 0; i < 16; ++i) {
        const float x = light + 0.32f * std::cos(0.02f * static_cast<float>(frame) + 0.3927f * static_cast<float>(i));
        most = std::fmax(most, std::fabs(s.Offset(43 + i, x, edge, Camera::Still)));
    }
    return std::fmax(most, std::fabs(s.Offset(59, light, edge, Camera::Still)));  // the cross in the middle
}
static void tippi(float edge) {
    for (const int late : {0, 2, 20}) {  // control goes a moment after the pointer comes up, or the pointer was brief
        Stage s; s.Map();
        run(s, 60, kPlay, 0.f, edge);
        for (int i = 0; i < late; ++i) s.Frame(kPlay, false, i < 3);
        float most = 0.f;
        for (int i = 0; i < 600; ++i) {
            s.Frame(kScene, false, i < 400 && late != 20);  // then her words, with the pointer gone
            most = std::fmax(most, ring(s, -1.2f + 0.004f * static_cast<float>(i), edge, i));
        }
        expect(s.Tippi() && most == 0.f, "the circle around Tippi's light stays round", edge);
        s.Frame(kPlay, false);
        expect(!s.Tippi(), "she is put away", edge);
        for (int i = 0; i < 60; ++i) s.Frame(kPlay, false);
        s.Frame(kScene, false);
        s.Offset(2, 0.5f, edge, Camera::Still);
        s.Frame(kScene, false);
        expect(!s.Tippi() && s.Offset(2, 0.9f, edge, Camera::Still) > 0.f, "the next scene has its wings back", edge);
    }
    {
        Stage s; s.Map();
        run(s, 60, kPlay, 0.f, edge);
        run(s, 60, kScene, 0.f, edge);
        for (int i = 0; i < 60; ++i) { s.Frame(kScene, false, true); s.Offset(2, 0.5f, edge, Camera::Still); }
        s.Frame(kScene, false, true);
        expect(!s.Tippi() && s.Offset(2, 0.9f, edge, Camera::Still) > 0.f, "touching the screen in a scene changes nothing", edge);
    }
    {
        Stage s;
        for (int i = 0; i < 60; ++i) s.Frame(kPlay, false, true);
        s.Map();
        s.Frame(kScene, true, true);
        expect(!s.Tippi() && s.Offset(1, 1.03f, edge, Camera::Still) > 0.f, "nor does a finger held into Mario's house", edge);
    }
    {
        Stage s; s.Map();
        run(s, 60, kPlay, 0.f, edge);
        s.Frame(kScene, false, true);
        s.Cut();
        s.Frame(kScene, false, true);
        expect(s.Tippi(), "still her after a jump of the camera", edge);
    }
}

static void camera() {
    bool take = false;
    CameraWatch c;
    expect(c.Frame(0.3f, 0.3f, take) == Camera::Still && !take, "a map starts with the camera standing", 1.f);
    float at = 0.f, reference = 0.f;
    int moving = 0;
    for (int i = 0; i < 120; ++i) {  // a slow pan: 0.002 of the view a frame
        at += 0.002f;
        moving += c.Frame(at, reference, take) == Camera::Moving;
        if (take) reference = at;
    }
    expect(moving > 100, "a slow pan is a move", 1.f);
    int still = 0;
    for (int i = 0; i < 60; ++i) still += c.Frame(at, reference, take) == Camera::Still;
    expect(still >= 29 && still <= 42, "standing again after half a second", 1.f);
    bool shaken = false;
    reference = at;
    for (int i = 0; i < 60; ++i) shaken |= c.Frame(at + (i % 2 ? 0.015f : -0.004f), reference, take) != Camera::Still;
    expect(!shaken, "a small shake is not a move", 1.f);
    expect(c.Frame(at + 2.f, reference, take) == Camera::Cut && take, "a cut", 1.f);
    expect(c.Frame(at + 2.f, at + 2.f, take) == Camera::Still, "which stands at once", 1.f);
    expect(StagedFromTheStart("aa1_01 2D") && StagedFromTheStart("aa1_02") && !StagedFromTheStart("aa4_01") && !StagedFromTheStart("he1_01")
               && !StagedFromTheStart("") && !StagedFromTheStart(nullptr), "which maps start staged", 1.f);
}

int main() {
    camera();
    for (const float edge : {1.f, 1.125f, 1.219f, 1.344f}) {
        draw(edge);
        who(edge);
        tippi(edge);
    }
    std::printf("stage_wings: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
