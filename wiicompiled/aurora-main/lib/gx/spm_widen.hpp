#pragma once
// SPM on a screen wider than 16:9 (Hor+): one place for what the wider view does to screen positions.
//
// The game works in its own 16:9 screen. Its 16:9 cameras get a horizontal factor below 1, so the same view
// height shows more to the sides, and everything they draw moves toward the middle by that factor. Whatever the
// game then does with its own screen coordinates has to move by the same factor as the drawing it goes with:
//  - the 4:3 camera that draws a copy of part of the screen back (doors, pipes, flip panels),
//  - a copy of part of the screen,
//  - a copy of the box around a drawing (paper characters: draw, read the box, copy the box),
//  - a clip rectangle with an edge inside the picture.
// What the game drew out to its own edge (fills, fades, curtains, bars) has to reach the picture's edge instead.
// That part also mends plain fills the game sized for 4:3, at 16:9 as well.
// At 16:9 and below every factor is 1 and nothing else here changes anything.
// Checked by tools/tests/run_host_tests.sh. No other header, so the check needs no renderer.

namespace aurora::gx::spm {

struct Span {  // left edge and width, in the game's screen units
  float x = 0.f;
  float width = 0.f;
};

struct ViewWiden {
  float projection = 1.f;  // for the draws made with the camera that was asked about
  float screen = 1.f;      // of the last screen-sized 16:9 camera, which copies of the screen follow
};

// `wide`: the screen's aspect while the view is widened, 0 when it isn't. `aspect`: the camera's own.
inline ViewWiden view_widen(float wide, float aspect, bool perspective, float viewportWidth, float viewportHeight,
                            float lastScreen) {
  if (wide <= 0.f) return {1.f, 1.f};
  // Screen-sized = drawn into (about) the whole EFB; smaller viewports are render-to-texture work. The ortho
  // height can't tell: SPM zooms its 2D camera in by shrinking it, which then went unwidened and stretched.
  if (viewportWidth < 600.f || viewportHeight < 440.f) return {1.f, lastScreen};
  if (aspect > 1.68f && aspect < 1.88f) return {aspect / wide, aspect / wide};
  // SPM's effects camera is 4:3 (door opening, pipes, flip panels: they redraw a copy of part of the screen). In
  // the Wii's anamorphic 16:9 frame it lines up with the 16:9 view, so it takes that view's factor too; left
  // alone, past 16:9 those effects came out stretched and off to the side of what they copy.
  if (perspective && aspect > 1.30f && aspect < 1.37f)
    return {lastScreen < 1.f ? lastScreen : (16.f / 9.f) / wide, lastScreen};
  return {1.f, lastScreen};
}

inline Span squeeze(const Span& span, float centre, float widen) {
  return {centre + (span.x - centre) * widen, span.width * widen};
}

// The box the game last read back around a drawing, and the factor that drawing had.
struct DrawnBox {
  float left = 1023.f, right = 0.f;  // empty
  float widen = 1.f;
  bool mixed = false;  // drawn with more than one factor
  bool read = false;   // the game has read it, so a copy of it can follow

  void add(float x, float drawWiden) {
    if (left > right) widen = drawWiden;
    else if (widen != drawWiden) mixed = true;
    if (x < left) left = x;
    if (x > right) right = x;
  }
  // The game rounds a copy out to the texture format's blocks.
  bool covers(const Span& copy) const {
    constexpr float slack = 16.f;
    return read && !mixed && left <= right && copy.x >= left - slack && copy.x + copy.width <= right + 1.f + slack;
  }
};

// A copy of the whole screen: from its left edge to the right edge of the game's picture (608 of the EFB's 640
// columns, the Fort Francis elevator's too) or of the EFB. One that runs on past them is no screen copy: it is the
// box of a piece of scenery drawn on its own, which the game lets reach 1024. In the 3D flip those are up to 1024
// wide and start anywhere, so their width alone says nothing.
inline bool whole_screen(const Span& copy, float screenWidth) {
  const float right = copy.x + copy.width;
  return copy.x <= screenWidth * 0.05f && right >= screenWidth * 0.9f &&
         (right <= screenWidth * 0.9625f || right == screenWidth);
}

// The factor of a screen copy. A copy of a drawn box goes with that drawing. Any other copy of part of the screen
// goes with the 16:9 view. Whole-screen copies stay as they are, since what they're drawn back with covers the
// whole screen.
inline float copy_widen(const Span& copy, float screenWidth, float screenWiden, const DrawnBox& box) {
  if (screenWiden >= 1.f) return 1.f;
  if (box.covers(copy)) return box.widen;
  return whole_screen(copy, screenWidth) ? 1.f : screenWiden;
}

// A clip rectangle over a widened camera's viewport. An edge on (or within 5% of) the edge of the view means "to
// the edge of the picture" and stays; one inside the picture moves with what is drawn.
inline Span clip(const Span& scissor, const Span& viewport, float widen) {
  if (widen >= 1.f || viewport.width <= 0.f || scissor.width <= 0.f) return scissor;
  const float centre = viewport.x + viewport.width * 0.5f, slack = viewport.width * 0.05f;
  const float right = scissor.x + scissor.width;
  const float newLeft = scissor.x <= viewport.x + slack ? scissor.x : centre + (scissor.x - centre) * widen;
  const float newRight =
      right >= viewport.x + viewport.width - slack ? right : centre + (right - centre) * widen;
  return {newLeft, newRight > newLeft ? newRight - newLeft : 0.f};
}

// A four-cornered draw that reaches the edge of the game's 16:9 view, stretched so that it reaches the picture's.
// The box is the draw's in the game's own view (-1 to 1); a point x of it goes to scale * x + shift.
struct Reach {
  bool changed = false;
  float scale = 1.f, shift = 0.f;
  float scaleY = 1.f, shiftY = 0.f;
};

struct ViewBox {
  float left = 0.f, bottom = 0.f, right = 0.f, top = 0.f;
};

// Sized for a 4:3 picture in the game's own 16:9 view, where 4:3 ends at 0.75 to each side: as wide as that
// picture, or the full height of the view with an edge there. For the log that finds what the game never widened.
inline bool sized_for_4x3(const ViewBox& box) {
  const auto at = [](float x, float edge) { return x > edge - 0.012f && x < edge + 0.012f; };
  const bool left = at(box.left, -0.75f), right = at(box.right, 0.75f);
  return (left && right) || ((left || right) && box.bottom <= -0.99f && box.top >= 0.99f);
}

// `overlay`: drawn over everything (no depth test). `plain`: one colour, no picture on it. `view169`: the camera is
// one of the game's 16:9 ones.
inline Reach reach_edges(const ViewBox& box, float widen, bool overlay, bool plain, bool view169) {
  if (!(box.right > box.left)) return {};
  // A plain fill or bar as wide as a 4:3 picture: made for 4:3 and never widened by the game, so it stops short on a
  // 16:9 screen too.
  if (plain && view169 && sized_for_4x3(box) && box.left < -0.7f && box.right > 0.7f &&
      (overlay || (box.bottom <= -0.99f && box.top >= 0.99f))) {
    const float scale = 2.f / (box.right - box.left);
    return {true, scale, -1.f - scale * box.left};
  }
  if (widen >= 1.f) return {};
  constexpr float edge = 0.99f;
  const bool left = box.left <= -edge, right = box.right >= edge;
  const bool whole = left && right && box.bottom <= -edge && box.top >= edge;
  // A fill made for the view (backdrop, sky, fade, curtain): the whole picture. Larger ones may be close-up
  // sprites, which must not change shape. The title screen's backdrop stops 2% short of the top.
  // What it is short of at the top and bottom is taken up as well, or the wide picture has a black strip there.
  const bool tall = box.bottom <= -0.93f && box.top >= 0.93f;
  const bool strip = tall && box.bottom > -1.02f && box.top < 1.02f && (box.bottom > -edge || box.top < edge);
  const float scaleY = strip ? 2.f / (box.top - box.bottom) : 1.f, shiftY = strip ? -1.f - scaleY * box.bottom : 0.f;
  if (left && right && tall && box.left >= -1.05f && box.right <= 1.05f) return {true, 1.f, 0.f, scaleY, shiftY};
  // One drawn over everything that stops just short of both sides too.
  if (overlay && tall && box.left <= -0.92f && box.right >= 0.92f && box.left >= -1.05f && box.right <= 1.05f) {
    const float scale = 2.f / (box.right - box.left);
    return {true, scale, -1.f - scale * box.left, scaleY, shiftY};
  }
  // Drawn over everything: a larger fill that still stops short, and plain bars and panels from an edge (letterbox
  // bars, curtains closing from the sides). The edge they reach goes out; their other edge stays with the view.
  if (!overlay || !(whole || (plain && (left || right)))) return {};
  const float inLeft = box.left * widen, inRight = box.right * widen;
  const float toLeft = left && inLeft > -1.f ? -1.f : inLeft, toRight = right && inRight < 1.f ? 1.f : inRight;
  if (toLeft == inLeft && toRight == inRight) return {};
  const float scale = (toRight - toLeft) / (box.right - box.left);
  return {true, scale, toLeft - scale * box.left};
}

// A picture on a fill that reach_edges stretched, drawn over everything. One made to fit the fill (a backdrop, a copy
// of the screen) stretches with it. One that is placed somewhere on it does not: Tippi's light is a round hole in a
// dark sheet over the screen, and stretched it was an oval that ran ahead of her pointer toward the sides. That one
// keeps its place and shape in the view, and the sheet shows more of it to the sides.
// `uLeft`, `uRight`: the texture coordinate at the fill's left and right edge, as the texture is read.
inline bool picture_fits(float uLeft, float uRight) {
  const float low = uLeft < uRight ? uLeft : uRight, high = uLeft < uRight ? uRight : uLeft;
  return low > -0.03f && low < 0.03f && high > 0.9f && high < 1.03f;
}

// A band from the view's left edge to its right edge. One with a picture that repeats and runs along it (the title
// screen's hills and block clouds) has more to show, so it goes on to the picture's edges. Any other stays.
inline bool spans_view(const ViewBox& box) {
  return box.left <= -0.99f && box.left >= -1.05f && box.right >= 0.99f && box.right <= 1.05f;
}

// Remembers which pictures run along what they are drawn on. At the moment one comes round to its start it looks
// like a still one made to fit, and the band would jump back for a few frames.
struct Running {
  struct Seen {
    const void* picture = nullptr;
    unsigned size = 0;
    float u = 0.f;
    bool runs = false;
  };
  Seen seen[16];
  unsigned next = 0;

  bool see(const void* picture, unsigned size, float u) {
    for (Seen& s : seen)
      if (s.picture == picture && s.size == size) {
        if (u - s.u > 0.00001f || s.u - u > 0.00001f) s.runs = true;
        s.u = u;
        return s.runs;
      }
    seen[next] = {picture, size, u, false};
    next = (next + 1) % 16;
    return false;
  }
};

struct Place {  // the coordinate s that goes into the texture matrix becomes scale * s + shift
  float scale = 1.f, shift = 0.f;
};

// `sLeft`, `sRight`: that coordinate at the fill's edges, box.left and box.right of the game's own view.
inline Place keep_place(const ViewBox& box, const Reach& reach, float widen, float sLeft, float sRight) {
  const float slope = (sRight - sLeft) / (box.right - box.left), middle = sLeft - slope * box.left;
  const float scale = reach.scale / widen;
  return {scale, slope * reach.shift / widen + middle * (1.f - scale)};
}

} // namespace aurora::gx::spm
