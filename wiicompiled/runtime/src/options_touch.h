#pragma once

// The Options menu worked with a finger: two looks, one set of rows and one gesture reader.
//
//   Side   a notebook card on the right half, the game in view beside it (the default).
//   Full   the notebook card across the screen, bookmark tabs down its left edge.
//
// Both take the same rows, tabs and selection the pad menu uses (settings_overlay.cpp) and
// differ only in Compute(), which says where everything goes. Draw() and Gestures read that one
// Layout, so what is drawn is always what is hit, in either look.
//
// Kept in its own file with no game or runtime headers, like options_notebook, so a host test
// can drive the exact code (runtime/tests/options_touch_tests.cpp). Coordinates are pixels, y
// down; every size is a multiple of `u`, a 1080th of the screen's height.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct ImDrawList;

namespace options_touch {

inline constexpr float kLabelSize = 48.0f;  // a row's own text, in units of u

enum class Look { Side, Full };

struct Rect {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool Has(float x, float y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; }
    float W() const { return x1 - x0; }
    float H() const { return y1 - y0; }
    float CX() const { return (x0 + x1) * 0.5f; }
    float CY() const { return (y0 + y1) * 0.5f; }
};

struct Row {
    std::string label;
    std::string value;  // empty: a button that runs something
    std::string help;
    bool heading = false;
    bool press = false;    // has a value, but pressing it is all it does: no arrows
    int cellCount = 0;     // a controller binding row: 2 or 3 slots, each its own button
    std::string cells[3];  // the slot's text
    std::string cellTokens[3];
    std::string cellNotes[3];
    int cellStyle = 2;
};

struct Screen {
    float w = 0, h = 0;
    float insetL = 0, insetR = 0;  // a camera cutout on either short edge, in pixels
};

struct State {
    const char* const* tabs = nullptr;
    int tabCount = 0;
    int playerTabs = 6;  // tabs past this many are the port's own pages, drawn in grey
    int tab = 0;
    int row = 0;  // -1: the tabs have a pad's focus
    int cell = 0;
    const char* promptTitle = nullptr;  // a yes/no card over the menu, or none
    const char* promptYes = nullptr;
    const char* promptNo = nullptr;
    int promptChoice = 1;  // which a pad has highlighted: 0 yes, 1 no
};

struct Pen {
    ImDrawList* list = nullptr;
    float t = 0.0f;     // seconds since the menu opened
    float open = 1.0f;  // 0..1 as it slides in
    // Text centred on y; originH 0 left, 1 centre, 2 right. Sizes and rings in pixels.
    std::function<void(const std::string& s, float x, float y, float size, uint32_t rgba, int originH, float outline,
                       uint32_t outlineRgba)>
        text;
    std::function<float(const std::string& s, float size)> measure;
    // A controller button's icon, `height` pixels tall: its width, or 0 when there is no art.
    std::function<float(const std::string& token, int style, float height)> iconWidth;
    std::function<bool(const std::string& token, int style, float x, float y, float height)> icon;
};

struct RowPlace {
    Rect row;               // the whole line, already scrolled
    Rect value;             // the value's box, or the button of an action row
    Rect left, right;       // the arrows' touch areas, inside `value`
    Rect cells[3];
};

struct Layout {
    float u = 1.0f;
    Look look = Look::Side;
    Rect card, close, list, track, thumb, note;
    std::vector<Rect> tabs;
    Rect tabStrip;           // where a sideways drag moves the tabs (Side)
    float tabsMax = 0.0f;    // how far the tabs can scroll
    std::vector<RowPlace> rows;
    float contentH = 0.0f, scrollMax = 0.0f;
    std::vector<std::string> helpLines;
    std::string helpTitle;
    float helpSize = 0.0f;
    Rect prompt, promptYes, promptNo;
};

using Measure = std::function<float(const std::string& s, float size)>;

Layout Compute(const Screen& screen, Look look, const State& state, const std::vector<Row>& rows, float scroll,
               float tabScroll, const Measure& measure);
void Draw(const Pen& pen, const Layout& layout, const State& state, const std::vector<Row>& rows, int pressedRow = -1,
          int pressedPart = 0);

struct Event {
    enum Type { None, Tab, Select, Step, Confirm, Cell, Close, PromptYes, PromptNo } type = None;
    int index = -1;  // tab or row
    int arg = 0;     // Step: -1 or +1. Cell: the slot.
};

enum class Phase { Down, Move, Up, Cancel };

// One finger works the menu; the rest are ignored until it lifts. What a touch means is fixed
// where it lands: a tap counts only if it lifts on the same thing, and a drag scrolls instead.
class Gestures {
public:
    // Fresh page: no finger, top of the list.
    void Reset();
    void PageChanged() { scroll_ = 0; fling_ = 0; part_ = None; }
    std::vector<Event> Touch(int id, Phase phase, float x, float y, double seconds, const Layout& layout,
                             const std::vector<Row>& rows);
    // Once a frame: a held arrow repeats, a flung list coasts.
    std::vector<Event> Tick(double seconds, const Layout& layout, const std::vector<Row>& rows);
    // Scrolls just enough that a row a pad moved to is in view.
    void Reveal(int row, const Layout& layout);
    void RevealTab(int tab, const Layout& layout);
    float Scroll() const { return scroll_; }
    float TabScroll() const { return tabScroll_; }
    int PressedRow() const { return part_ == LeftArrow || part_ == RightArrow || part_ == Value || part_ == CellPart ? index_ : -1; }
    int PressedPart() const { return part_ == LeftArrow ? -1 : part_ == RightArrow ? 1 : 0; }

private:
    enum Part { None, TabPart, RowPart, LeftArrow, RightArrow, Value, CellPart, CloseButton, Track, ListArea, Yes, No };
    Part PartAt(float x, float y, const Layout& layout, const std::vector<Row>& rows, int& index, int& cell) const;
    void ClampScroll(const Layout& layout);

    int finger_ = -1;
    Part part_ = None;
    int index_ = -1, cell_ = 0;
    std::string label_;  // the row the finger landed on, in case the page changed under it
    float downX_ = 0, downY_ = 0, lastY_ = 0, startScroll_ = 0, startTabScroll_ = 0;
    double downAt_ = 0, lastAt_ = 0, repeatAt_ = 0, tickAt_ = 0;
    bool dragging_ = false, draggingTabs_ = false, repeated_ = false;
    float scroll_ = 0, tabScroll_ = 0, fling_ = 0;
};

} // namespace options_touch
