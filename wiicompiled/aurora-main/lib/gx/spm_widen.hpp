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
// At 16:9 and below every factor is 1 and nothing here changes anything.
// Checked by tools/tests/run_spm_widen_test.sh. No other header, so the check needs no renderer.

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

// The factor of a screen copy. A copy of a drawn box goes with that drawing. Any other copy of part of the screen
// goes with the 16:9 view. Full-width copies stay full-width, since what they're drawn back with covers the whole
// screen; near-full ones too (the Fort Francis elevator's is 608 of 640 wide).
inline float copy_widen(const Span& copy, float screenWidth, float screenWiden, const DrawnBox& box) {
  if (screenWiden >= 1.f) return 1.f;
  if (box.covers(copy)) return box.widen;
  return copy.width < screenWidth * 0.75f ? screenWiden : 1.f;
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

} // namespace aurora::gx::spm
