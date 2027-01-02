// Doors, crowds and clip rectangles on wide screens: does everything the game does with its own screen
// coordinates land where its picture is? Runs the renderer's own rules (aurora-main/lib/gx/spm_widen.hpp).
#include "gx/spm_widen.hpp"

#include <cmath>
#include <cstdio>
#include <initializer_list>

using namespace aurora::gx::spm;

static int g_checks = 0, g_failed = 0;
static void near(float got, float want, const char* what, float aspect, float slack = 0.01f) {
  ++g_checks;
  if (std::fabs(got - want) <= slack) return;
  ++g_failed;
  std::printf("FAILED %s at %.3f: got %.3f, wanted %.3f\n", what, aspect, got, want);
}

static void check_true(bool ok, const char* what, float aspect) { near(ok ? 1.f : 0.f, 1.f, what, aspect); }

constexpr float kWidth = 640.f;
static float kPort = 640.f, kCentre = 320.f;  // the game's screen: SPM's is 608 of the EFB's 640 columns
// Where a point the game puts at screen x ends up in the picture, through a camera with this factor.
static float shown(float x, float widen) { return kCentre + (x - kCentre) * widen; }

static void check(float surface) {
  const float wide = surface > 16.f / 9.f + 0.001f ? surface : 0.f;  // display_settings.cpp's ApplyGameCanvas
  const float want = wide > 0.f ? (16.f / 9.f) / wide : 1.f;
  constexpr float k169 = 16.f / 9.f, k43 = 4.f / 3.f;

  const auto view = view_widen(wide, k169, true, kPort, 480.f, 1.f);
  near(view.projection, want, "16:9 camera", surface);
  near(view.screen, want, "screen copies follow it", surface);

  // The door: copied from the screen at x 380 to 470, drawn back by the 4:3 camera over the same place.
  const auto effects = view_widen(wide, k43, true, kPort, 480.f, view.screen);
  const Span door{380.f, 90.f};
  const Span copied = squeeze(door, kCentre, copy_widen(door, kWidth, view.screen, {}));
  near(copied.x, shown(door.x, view.projection), "door copy, left edge", surface);
  near(copied.x + copied.width, shown(door.x + door.width, view.projection), "door copy, right edge", surface);
  near(shown(door.x, effects.projection), copied.x, "door drawn back, left edge", surface);
  near(shown(door.x + door.width, effects.projection), copied.x + copied.width, "door drawn back, right edge", surface);
  // ... also when the effect comes before the first 16:9 camera.
  near(view_widen(wide, k43, true, kPort, 480.f, 1.f).projection, want, "effects camera first", surface);
  // 4:3 but flat (the menus and text) or not the whole screen (textures): left alone.
  near(view_widen(wide, k43, false, kPort, 480.f, view.screen).projection, 1.f, "4:3 flat camera", surface);
  near(view_widen(wide, k169, true, 256.f, 256.f, view.screen).projection, 1.f, "small viewport", surface);

  // The whole screen, and the elevator's near-full copy, stay as they are.
  near(copy_widen({0.f, 640.f}, kWidth, view.screen, {}), 1.f, "full copy", surface);
  near(copy_widen({0.f, 608.f}, kWidth, view.screen, {}), 1.f, "near-full copy", surface);

  // The 3D flip: scenery drawn on its own, its box copied, and the copy drawn back over the same place. The boxes
  // are those of a run on a 19.5:9 phone; the ones past the screen's edge used to be taken for whole-screen copies.
  for (const Span& box : {Span{448.f, 576.f}, Span{208.f, 816.f}, Span{216.f, 414.f}, Span{0.f, 1024.f}, Span{0.f, 630.f},
                          Span{60.f, 500.f}}) {
    const Span got = squeeze(box, kCentre, copy_widen(box, kWidth, view.screen, {}));
    near(got.x, shown(box.x, effects.projection), "flip scenery, left edge", surface);
    near(got.x + got.width, shown(box.x + box.width, effects.projection), "flip scenery, right edge", surface);
  }

  // A paper character: drawn, its box read, the box copied. With its own flat camera and with the view's.
  for (const float drawn : {1.f, view.projection}) {
    DrawnBox box;
    box.add(200.f, drawn);
    box.add(300.f, drawn);
    const Span copy{196.f, 112.f};
    near(copy_widen(copy, kWidth, view.screen, box), view.screen, "box not read yet: a screen copy", surface);
    box.read = true;
    const Span got = squeeze(copy, kCentre, copy_widen(copy, kWidth, view.screen, box));
    near(got.x, shown(copy.x, drawn), "character copy, left edge", surface);
    near(got.x + got.width, shown(copy.x + copy.width, drawn), "character copy, right edge", surface);
    near(copy_widen(door, kWidth, view.screen, box), view.screen, "a copy elsewhere is not the box's", surface);
  }

  // Clip rectangles: open edges stay open, edges inside the picture move with it.
  const Span port{0.f, kPort};
  Span clipped = clip({0.f, kPort}, port, view.projection);
  near(clipped.x, 0.f, "open clip, left", surface);
  near(clipped.x + clipped.width, kPort, "open clip, right", surface);
  clipped = clip({0.f, 608.f}, port, view.projection);
  near(clipped.x + clipped.width, 608.f, "nearly open clip, right", surface);
  clipped = clip({160.f, kPort - 160.f}, port, view.projection);
  near(clipped.x, shown(160.f, view.projection), "clip from the left", surface);
  near(clipped.x + clipped.width, kPort, "clip from the left, right edge", surface);
  clipped = clip({200.f, 100.f}, port, view.projection);
  near(clipped.x, shown(200.f, view.projection), "clip window, left", surface);
  near(clipped.x + clipped.width, shown(300.f, view.projection), "clip window, right", surface);
}

// Fills, bars and curtains the game draws to the edge of its own view.
static void check_reach(float widen) {
  const auto at = [&](const Reach& r, float x) { return r.changed ? r.scale * x + r.shift : x * widen; };
  const auto expect = [&](const char* what, const ViewBox& box, bool overlay, bool plain, float left, float right) {
    const Reach r = reach_edges(box, widen, overlay, plain, true);
    near(at(r, box.left), left, what, widen, 0.0001f);
    near(at(r, box.right), right, what, widen, 0.0001f);
  };
  const float w = widen;
  expect("backdrop", {-1.f, -1.f, 1.f, 1.f}, false, false, -1.f, 1.f);
  expect("title backdrop, 456 of 480 lines", {-1.008f, -1.f, 1.008f, 0.95f}, true, false, -1.008f, 1.008f);
  expect("one just short of the sides", {-0.932f, -1.f, 0.932f, 0.96f}, true, false, widen < 1.f ? -1.f : -0.932f,
         widen < 1.f ? 1.f : 0.932f);
  expect("a wall in the scene that happens to span it", {-0.94f, -1.f, 0.94f, 0.96f}, false, false, -0.94f * w, 0.94f * w);
  expect("fade", {-1.f, -1.f, 1.f, 1.f}, true, true, -1.f, 1.f);
  expect("close-up sprite keeps its shape", {-1.1f, -1.4f, 1.1f, 1.4f}, false, false, -1.1f * w, 1.1f * w);
  const float big = 1.1f * w < 1.f ? 1.f : 1.1f * w;
  expect("larger fill over everything", {-1.1f, -1.1f, 1.1f, 1.1f}, true, false, -big, big);
  expect("huge fill already covers", {-3.f, -3.f, 3.f, 3.f}, true, true, -3.f * w, 3.f * w);
  expect("letterbox bar", {-1.f, 0.8f, 1.f, 1.f}, true, true, -1.f, 1.f);
  expect("left curtain", {-1.f, -1.f, -0.4f, 1.f}, true, true, -1.f, -0.4f * w);
  expect("right curtain", {0.4f, -1.f, 1.f, 1.f}, true, true, 0.4f * w, 1.f);
  expect("panel inside the view", {-0.5f, -0.5f, 0.5f, 0.5f}, true, true, -0.5f * w, 0.5f * w);
  expect("picture on a band stays", {-1.f, 0.8f, 1.f, 1.f}, true, false, -w, w);
  expect("4:3 fill", {-0.75f, -1.f, 0.75f, 1.f}, false, true, -1.f, 1.f);
  expect("4:3 bar", {-0.75f, 0.8f, 0.75f, 1.f}, true, true, -1.f, 1.f);
  expect("4:3 picture stays", {-0.75f, -1.f, 0.75f, 1.f}, true, false, -0.75f * w, 0.75f * w);
  expect("4:3 band in the scene stays", {-0.75f, 0.f, 0.75f, 0.5f}, false, true, -0.75f * w, 0.75f * w);
  near(reach_edges({-0.75f, -1.f, 0.75f, 1.f}, widen, true, true, false).changed ? 1.f : 0.f, 0.f, "not a 16:9 camera", widen);
  expect("ground in the scene stays", {-1.f, -1.f, 1.f, -0.5f}, false, true, -w, w);
}

// The title screen: its backdrop, 2% short at the top and bottom, and the bands of hills and block clouds that run
// along it. The numbers are from a recording on a 19.5:9 phone.
static void check_title(float widen) {
  const Reach sky = reach_edges({-1.008f, -0.96f, 1.008f, 0.96f}, widen, true, false, true);
  near(sky.scaleY * 0.96f + sky.shiftY, widen < 1.f ? 1.f : 0.96f, "the sky's top", widen, 0.0001f);
  near(sky.scaleY * -0.96f + sky.shiftY, widen < 1.f ? -1.f : -0.96f, "the sky's bottom", widen, 0.0001f);
  const Reach whole = reach_edges({-1.f, -1.f, 1.f, 1.f}, widen, true, false, true);
  check_true(whole.scaleY == 1.f && whole.shiftY == 0.f, "a whole fill keeps its height", widen);
  const ViewBox hills{-1.008f, -1.f, 1.008f, -0.2f};
  check_true(!reach_edges(hills, widen, true, false, true).changed, "a band is not a fill", widen);
  check_true(spans_view(hills) && !spans_view({-0.9f, -1.f, 0.9f, -0.2f}) && !spans_view({-1.3f, -1.f, 1.3f, -0.2f}),
             "which bands go from edge to edge", widen);
  if (widen < 1.f) {
    const Reach on{true, 1.f, 0.f};
    for (const float from : {0.f, 0.4f, -7.3f}) {  // 1.25 pictures across the view, wherever they have run to
      const float per = 1.25f / 2.016f;
      const auto hill = [&](float x) { return from + (x + 1.008f) * per; };
      const Place place = keep_place(hills, on, widen, hill(-1.008f), hill(1.008f));
      for (const float x : {-1.f, 0.f, 0.6f}) {  // in the game's view, so at x * widen in the picture
        const float s = hill(x * widen);         // (the stretched band has the old coordinate of x * widen there)
        near(place.scale * s + place.shift, hill(x), "the hills stay where they were", widen, 0.001f);
      }
    }
  }
  Running running;
  int clouds = 0, still = 0;
  check_true(!running.see(&clouds, 1, 0.f) && !running.see(&still, 1, 0.f), "nothing runs at first sight", widen);
  check_true(running.see(&clouds, 1, 0.001f), "moved: it runs", widen);
  check_true(running.see(&clouds, 1, 0.001f) && running.see(&clouds, 1, 0.f), "and still does, paused or back at its start", widen);
  check_true(!running.see(&still, 1, 0.f) && !running.see(&clouds, 2, 0.5f), "others don't", widen);
}

// Pictures on a fill stretched over the whole picture: fitted ones stretch with it, placed ones keep their place.
static void check_pictures(float widen) {
  check_true(picture_fits(0.f, 1.f) && picture_fits(1.f, 0.f) && picture_fits(0.f, 0.95f), "a picture made for the fill", widen);
  check_true(!picture_fits(-1.2f, 2.2f) && !picture_fits(0.3f, 0.7f) && !picture_fits(0.5f, 1.5f), "a picture placed on it", widen);
  // Tippi's light: a round picture 0.4 of the view wide on a sheet over the whole view, its middle where she points.
  for (const ViewBox& box : {ViewBox{-1.f, -1.f, 1.f, 1.f}, ViewBox{-1.1f, -1.1f, 1.1f, 1.1f}})
    for (const float pointed : {-1.1f, -0.9f, 0.f, 0.35f, 1.04f}) {
      const Reach reach = reach_edges(box, widen, true, false, true);
      const auto light = [&](float x) { return (x - pointed) / 0.4f + 0.5f; };  // across the picture, 0 to 1
      const float sLeft = light(box.left), sRight = light(box.right);
      const Place place = keep_place(box, reach, widen, sLeft, sRight);
      const float from = reach.changed ? reach.scale * box.left + reach.shift : box.left * widen;
      const float to = reach.changed ? reach.scale * box.right + reach.shift : box.right * widen;
      if (!reach.changed) continue;
      const auto seen = [&](float x) {  // the light's coordinate at x of the wide picture
        const float s = sLeft + (sRight - sLeft) * (x - from) / (to - from);
        return place.scale * s + place.shift;
      };
      near(seen(pointed * widen), 0.5f, "the light is where she points", widen, 0.001f);
      near(seen((pointed + 0.2f) * widen), 1.f, "and as wide as the view makes it", widen, 0.001f);
    }
}

// What the log calls sized for 4:3, in the game's own 16:9 view.
static void check_4x3() {
  const auto expect = [](const char* what, const ViewBox& box, bool want) {
    near(sized_for_4x3(box) ? 1.f : 0.f, want ? 1.f : 0.f, what, 16.f / 9.f);
  };
  expect("a 4:3 backdrop", {-0.75f, -1.f, 0.75f, 1.f}, true);
  expect("a 4:3 wide band", {-0.75f, 0.2f, 0.75f, 0.6f}, true);
  expect("a wall ending at the 4:3 edge", {-0.2f, -1.f, 0.75f, 1.f}, true);
  expect("a full backdrop", {-1.f, -1.f, 1.f, 1.f}, false);
  expect("a small sprite that happens to end there", {0.6f, -0.1f, 0.75f, 0.1f}, false);
}

int main() {
  check_4x3();
  for (const float widen : {1.f, 0.889f, 0.821f, 0.744f}) {
    check_reach(widen);
    check_pictures(widen);
    check_title(widen);
  }
  // 4:3 and 16:10 tablets, 16:9, 18:9, the S25's 19.5:9 whole and without a cutout strip on one side, 21:9, 2.39:1.
  for (const float surface : {4.f / 3.f, 1.6f, 16.f / 9.f, 2.f, 2340.f / 1080.f, (2340.f - 90.f) / 1080.f, 21.f / 9.f, 2.39f})
    for (const float port : {640.f, 608.f}) {
      kPort = port;
      kCentre = port * 0.5f;
      check(surface);
    }
  std::printf("spm_widen: %d checks, %d failed\n", g_checks, g_failed);
  return g_failed != 0;
}
