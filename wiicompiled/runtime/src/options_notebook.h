#pragma once

// The Notebook look of the Options card (Display > Menu look), drawn beside the Classic card in
// settings_overlay.cpp. It takes the same rows and selection the Classic card draws and only
// changes how they look: the pages become bookmark ribbons on the card's top edge, the page name
// is written on the card, the selected row gets a highlighter swipe, values sit on paper tags and
// the help is on a taped note. Built to the approved proposal (port-audit spm.png, Dec 2026).
//
// Kept in its own file, with no game or runtime headers, so a desktop harness can render this
// exact code. Text goes through the caller's `text` and `measure`, which use the game's own font
// when it has loaded from the player's files (nothing from the game is shipped) and the ImGui
// font otherwise.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct ImDrawList;

namespace options_notebook {

struct Row {
    std::string label;
    std::string value;   // empty: an action row
    std::string value2;  // the second cell of a two-cell table row
    std::string help;
    bool heading = false;
    bool cells = false;
    std::string value3;  // only where a third input exists
    int cellCount = 2;
    // A binding cell's live input token and the note that must survive its
    // icon (a conflict, hand-edited extras), plus the pad style. The value
    // strings stay the whole text for a token with no art, not set and a
    // capture. An empty token is never an icon.
    std::string cellTokens[3];
    std::string cellNotes[3];
    int cellStyle = 2;
};

struct Pen {
    ImDrawList* list = nullptr;
    // Layout units to screen: x right and y up from the game picture's centre, `k` pixels per unit.
    float centerX = 0.0f, centerY = 0.0f, k = 1.0f;
    float pop = 1.0f;  // the card's unfold, 0..1, applied to y like the Classic card
    float t = 0.0f;    // seconds since the menu opened (the cursor's bob)
    // Draws `s` at layout (x, y), vertically centred; originH 0 left, 1 centre, 2 right. `outline`
    // is a ring in layout units around the text in `outlineRgba`. Colours are 0xRRGGBBAA.
    std::function<void(const std::string& s, float x, float y, float size, uint32_t rgba, int originH, float outline,
                       uint32_t outlineRgba)>
        text;
    std::function<float(const std::string& s, float size)> measure;  // width in layout units
    // The caller's button icons, as callbacks so no texture type or icon
    // cache lives in this header. iconWidth is the ink chip's width in
    // layout units at a chip height, or 0 when the token has no art (the
    // cell keeps its text); icon draws the chip with its left edge at x,
    // vertically centred on y. Either may be empty: text everywhere.
    std::function<float(const std::string& token, int style, float height)> iconWidth;
    std::function<bool(const std::string& token, int style, float x, float y, float height)> icon;
};

struct State {
    const char* const* tabs = nullptr;
    int tabCount = 0;
    int playerTabs = 6;    // tabs past this many are the port's own pages (Developer, Diagnostics)
    int tab = 0;
    int row = 0;           // -1: the tab ribbons have the focus
    int gamepadCol = 0;    // the focused cell of a two-cell row
    bool plates = false;   // press-to-run rows are drawn as buttons (the Switch build)
    const char* footer = "";
    const char* pageNote = nullptr;  // a page's own standing line (the Switch Controls page), or none
};

void Draw(const Pen& pen, const State& state, const std::vector<Row>& rows);

} // namespace options_notebook
