#include "options_notebook.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>

// The Notebook look, element by element from the approved proposal (spm.png, Dec 2026). Every
// position below is in the same layout units as the Classic card (x right and y up from the game
// picture's centre, 456 units across its height), so the two looks share one scale. Where the
// proposal's numbers came from a fixed-size mock (one page name, two-line help), the code keeps
// those numbers for that case and grows from them; the comments say where.
namespace options_notebook {
namespace {

constexpr uint32_t kInk = 0x18120CFFu, kRed = 0xDC3C28FFu, kFoot = 0x8A7A68FFu;

ImU32 Col(uint32_t rgba) { return IM_COL32(rgba >> 24, (rgba >> 16) & 255, (rgba >> 8) & 255, rgba & 255); }

struct Painter {
    const Pen& pen;
    ImVec2 S(float x, float y) const { return ImVec2(pen.centerX + x * pen.k, pen.centerY - y * pen.k * pen.pop); }
    float L(float units) const { return units * pen.k; }
    void Box(float x0, float y0, float x1, float y1, uint32_t fill, float round, float border = 0.0f,
             uint32_t ink = kInk) const {
        pen.list->AddRectFilled(S(x0, y0), S(x1, y1), Col(fill), L(round));
        if (border > 0.0f) pen.list->AddRect(S(x0, y0), S(x1, y1), Col(ink), L(round), 0, L(border));
    }
    void Tri(float ax, float ay, float bx, float by, float cx, float cy, uint32_t rgba) const {
        pen.list->AddTriangleFilled(S(ax, ay), S(bx, by), S(cx, cy), Col(rgba));
    }
    void Line(float x0, float y0, float x1, float y1, uint32_t rgba, float width) const {
        pen.list->AddLine(S(x0, y0), S(x1, y1), Col(rgba), L(width));
    }
    // A doodled underline: a sine wave of 3 units every 9 units along x, the proposal's squiggle.
    void Squiggle(float x0, float x1, float y, uint32_t rgba, float width) const {
        ImVec2 pts[256];
        int n = 0;
        for (float x = x0; x <= x1 && n < 256; x += 3.0f) pts[n++] = S(x, y + 3.0f * std::sin((x - x0) / 9.0f));
        pen.list->AddPolyline(pts, n, Col(rgba), 0, L(width));
    }
    void Text(const std::string& s, float x, float y, float size, uint32_t rgba, int originH = 0,
              float outline = 0.0f, uint32_t outlineRgba = kInk) const {
        pen.text(s, x, y, size, rgba, originH, outline, outlineRgba);
    }
    // The size at which `s` fits `maxW` units (never larger than `size`).
    float Fit(const std::string& s, float size, float maxW) const {
        const float w = pen.measure(s, size);
        return w > maxW ? size * maxW / w : size;
    }
};

// Breaks `text` at spaces into lines no wider than `maxW` units at `size`. A single word wider
// than the line is kept whole on its own line.
std::vector<std::string> Wrap(const Painter& p, const std::string& text, float size, float maxW) {
    std::vector<std::string> lines;
    std::string cur;
    size_t i = 0;
    while (i < text.size()) {
        const size_t j = text.find(' ', i);
        const std::string word = text.substr(i, j == std::string::npos ? std::string::npos : j - i);
        i = j == std::string::npos ? text.size() : j + 1;
        if (word.empty()) continue;
        const std::string tryLine = cur.empty() ? word : cur + " " + word;
        if (cur.empty() || p.pen.measure(tryLine, size) <= maxW) {
            cur = tryLine;
        } else {
            lines.push_back(cur);
            cur = word;
        }
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

// Turns the vertices from `first` on about (cx, cy) in pixels, counter-clockwise on screen by
// `degrees`, so the help note reads as a card taped on slightly crooked. Works on whatever was
// drawn, the game font's glyph quads included.
void TurnVertices(ImDrawList* list, int first, float cx, float cy, float degrees) {
    const float a = degrees * 3.14159265f / 180.0f, c = std::cos(a), s = std::sin(a);
    for (int i = first; i < list->VtxBuffer.Size; ++i) {
        ImVec2& v = list->VtxBuffer[i].pos;
        const float dx = v.x - cx, dy = v.y - cy;
        v = ImVec2(cx + dx * c + dy * s, cy - dx * s + dy * c);
    }
}

} // namespace

void Draw(const Pen& pen, const State& st, const std::vector<Row>& rows) {
    const Painter p{pen};
    const float hw = 340.0f, top = 176.0f, bottom = -224.0f;  // the card, a little lower than Classic's
    const float t = pen.t;

    p.Box(-hw + 12, top - 12, hw + 12, bottom - 12, 0x0000005Au, 18.0f);  // shadow

    // Bookmark ribbons behind the card's top edge: the player pages in their own colours on the
    // left, the port's own pages (Developer, Diagnostics) set apart on the right in grey.
    static constexpr uint32_t kRibbon[] = {0xDC463CFFu, 0x4082DCFFu, 0x5AAA50FFu, 0xF0AA28FFu, 0xAA5ABEFFu, 0x3CAAAAFFu};
    const float rw = 68.0f;
    const int player = std::min(st.playerTabs, st.tabCount);
    for (int i = 0; i < player; ++i) {
        const float x0 = -hw + 34 + i * (rw + 6);
        const bool sel = i == st.tab, focus = sel && st.row < 0;
        const float tip = top + (sel ? 46.0f : 30.0f);
        p.Box(x0, tip, x0 + rw, top - 10, kRibbon[i % 6], 0.0f, focus ? 3.0f : 0.75f, focus ? kRed : kInk);
        p.Line(x0, tip, x0 + rw, tip, focus ? kRed : kInk, 3.0f);
        const float size = sel ? 16.0f : 14.0f;
        p.Text(st.tabs[i], x0 + rw / 2, tip - 13, p.Fit(st.tabs[i], size, rw - 10), 0xFFFFFFFFu, 1);
    }
    const int port = st.tabCount - player;
    for (int j = 0; j < port; ++j) {
        const int i = player + j;
        const float x0 = hw - 30 - (port - j) * (rw + 4);
        const bool sel = i == st.tab, focus = sel && st.row < 0;
        // Not in the proposal, which only drew a player page as the current one: a current port
        // page rises like a player ribbon does, so the card always shows where you are.
        const float tip = top + (sel ? 38.0f : 22.0f);
        p.Box(x0, tip, x0 + rw, top - 10, 0x968C7DFFu, 0.0f, focus ? 3.0f : 0.75f, focus ? kRed : kInk);
        const float size = sel ? 14.0f : 12.0f;
        p.Text(st.tabs[i], x0 + rw / 2, tip - 11, p.Fit(st.tabs[i], size, rw - 8), 0xFAF5E6FFu, 1);
    }
    if (port > 0) {
        if (st.tab < player) {
            p.Text("port tools", hw - 30 - (rw + 4) + 2, top + 34, 11.0f, 0xE6E1D2FFu, 1);
        }
        // While a port page is open its raised ribbon would cover the label, and there is no
        // room beside the group or above it on a 16:9 screen, so the label is left out then.
    }

    // The paper card, its notebook margin and ruled lines.
    p.Box(-hw, top, hw, bottom, 0xFFFCF0FFu, 18.0f, 6.0f);
    p.Line(-hw + 44, top - 6, -hw + 44, bottom + 6, 0xE6787896u, 1.5f);
    for (float ly = top - 70.0f; ly > bottom + 20.0f; ly -= 30.0f) p.Line(-hw + 18, ly, hw - 18, ly, 0xAAC8E65Au, 1.5f);

    // The yellow Options tab, kept, and the page's name written on the card with a doodled
    // underline. The proposal's underline ran 106 units under "Display"; it follows the name's
    // width here (width + 10, which is 106 for Display) so it fits every page.
    p.Box(-hw + 20, top + 2, -hw + 200, top - 44, 0xFFD640FFu, 14.0f, 5.0f);
    p.Text("Options", -hw + 110, top - 21, 30.0f, 0xFFFFFFFFu, 1, 2.2f);
    const std::string page = st.tab >= 0 && st.tab < st.tabCount ? st.tabs[st.tab] : "";
    const float pageSize = p.Fit(page, 26.0f, hw - 40 - (-hw + 224));
    p.Text(page, -hw + 224, top - 22, pageSize, kInk, 0);
    p.Squiggle(-hw + 224, -hw + 224 + pen.measure(page, pageSize) + 10.0f, top - 40, kRed, 3.0f);

    // The help note, laid out first because the rows give up whatever room it takes. At two
    // lines it is the proposal's note exactly (557 by 75 units); each further line adds one line
    // step above, and past six lines the text steps down a point at a time to a floor of 9, the
    // Classic card's rule, so the long Diagnostics helps still fit.
    const std::string help = st.row >= 0 && st.row < int(rows.size()) ? rows[size_t(st.row)].help
                                                                     : "Left and right pick a page.";
    const std::string noteTitle = st.row >= 0 && st.row < int(rows.size()) ? rows[size_t(st.row)].label : page;
    const float nx0 = -276.0f, nx1 = 281.0f, nBottom = -184.0f;
    float helpSize = 14.0f;
    std::vector<std::string> lines = Wrap(p, help, helpSize, nx1 - nx0 - 24.0f);
    while (lines.size() > 6 && helpSize > 9.0f) {
        helpSize -= 1.0f;
        lines = Wrap(p, help, helpSize, nx1 - nx0 - 24.0f);
    }
    const float lineStep = 17.8f * helpSize / 14.0f;
    const float nTop = nBottom + 75.0f + std::max(0, int(lines.size()) - 2) * lineStep;

    // Rows: section headings in blue with a doodled underline, the selected row under a
    // highlighter swipe with the pointing cursor in the margin, values on small paper tags.
    const float rowH = 30.0f, rowsTop = top - 72.0f;
    float rowsBottom = nTop + 30.0f;
    if (st.pageNote) rowsBottom += 30.0f;  // the page's standing line sits between the rows and the note
    const int visible = std::max(1, int((rowsTop - rowsBottom) / rowH) + 1);
    static int first = 0;  // the list scrolls to keep the selected row in view
    if (st.row >= 0 && st.row < first) first = st.row;
    if (st.row >= first + visible) first = st.row - visible + 1;
    first = std::clamp(first, 0, std::max(0, int(rows.size()) - visible));
    float y = rowsTop;
    for (int i = first; i < int(rows.size()) && i < first + visible; ++i, y -= rowH) {
        const Row& row = rows[size_t(i)];
        if (row.heading) {
            p.Text(row.label, -hw + 54, y, 18.0f, 0x2A5AB0FFu, 0);
            p.Squiggle(-hw + 54, -hw + 54 + float(row.label.size()) * 10.0f, y - 13, 0x2A5AB0FFu, 1.5f);
            continue;
        }
        const bool sel = i == st.row;
        const bool action = row.value.empty() && !row.cells;
        const bool plate = action && st.plates;
        if (sel && !plate) {
            // The highlighter swipe: a slightly crooked band, translucent yellow, wider at its start.
            const ImVec2 q[4] = {p.S(-hw + 53, y + 10.8f), p.S(hw - 26, y + 14.5f), p.S(hw - 30.4f, y - 14.5f),
                                 p.S(-hw + 50, y - 12.3f)};
            pen.list->AddConvexPolyFilled(q, 4, IM_COL32(255, 226, 80, 170));
            const float bob = std::sin(t * 8.0f) * 3.0f;
            p.Tri(-hw + 22 + bob, y + 9, -hw + 38 + bob, y, -hw + 22 + bob, y - 9, kRed);
        }
        if (row.cells) {
            // The gamepad binding table: the action's name and one paper tag per slot, the
            // focused slot ringed in red like the Classic card's.
            // A third tag only where a third input exists (ZL at the
            // defaults); not set is a dashed, unfilled tag. A live input
            // is its Kenney icon on an ink chip where the caller has art
            // for it, its text label where it does not. Same content and
            // columns as the Classic card.
            const bool three = row.cellCount > 2;
            p.Text(row.label, -hw + 66, y, p.Fit(row.label, 16.0f, three ? 150.0f : 180.0f), kInk, 0);
            const float centres[3] = {three ? -40.0f : -5.0f, three ? 90.0f : 169.0f, 220.0f};
            const float cellW = three ? 124.0f : 160.0f;
            const std::string* cells[3] = {&row.value, &row.value2, &row.value3};
            for (int c = 0; c < row.cellCount; ++c) {
                const bool focus = sel && c == st.gamepadCol;
                const bool unset = *cells[c] == "not set";
                if (!unset || focus)
                    p.Box(centres[c] - cellW / 2, y + 12, centres[c] + cellW / 2, y - 12,
                          focus ? 0xFFFAE4FFu : 0xFAF0D2FFu, 6.0f, focus ? 3.0f : 2.5f, focus ? kRed : kInk);
                else
                    for (float dx = -cellW / 2; dx < cellW / 2; dx += 12.0f) {
                        p.Line(centres[c] + dx, y + 12, centres[c] + std::min(dx + 7.0f, cellW / 2), y + 12, 0x6E6152FFu, 1.5f);
                        p.Line(centres[c] + dx, y - 12, centres[c] + std::min(dx + 7.0f, cellW / 2), y - 12, 0x6E6152FFu, 1.5f);
                    }
                const float iconW = unset || !pen.iconWidth || !pen.icon
                                        ? 0.0f
                                        : pen.iconWidth(row.cellTokens[c], row.cellStyle, 22.0f);
                if (iconW > 0.0f) {
                    // The icon and its note as one centred group: a conflict
                    // or hand-edited extras are never dropped with the label.
                    const std::string& note = row.cellNotes[c];
                    const float noteSize = note.empty() ? 12.0f : p.Fit(note, 12.0f, cellW - 10.0f - iconW - 6.0f);
                    const float noteW = note.empty() ? 0.0f : pen.measure(note, noteSize);
                    const float groupW = iconW + (note.empty() ? 0.0f : 6.0f + noteW);
                    const float x = centres[c] - groupW / 2;
                    pen.icon(row.cellTokens[c], row.cellStyle, x, y, 22.0f);
                    if (!note.empty()) p.Text(note, x + iconW + 6.0f, y, noteSize, kInk, 0);
                } else {
                    p.Text(*cells[c], centres[c], y, p.Fit(*cells[c], 15.0f, cellW - 10.0f), unset ? 0x6E6152FFu : kInk, 1);
                }
            }
            continue;
        }
        if (plate) {
            // A press-to-run row stays a button, as on the Classic card: yellow when selected.
            const float size = p.Fit(row.label, 19.0f, 2 * hw - 100.0f);
            const float w = pen.measure(row.label, size);
            p.Box(-hw + 52, y + 14, -hw + 80 + w, y - 14, sel ? 0xFEE685FFu : 0xECE4D2FFu, 9.0f, 3.0f);
            p.Text(row.label, -hw + 66, y, size, kInk, 0);
            continue;
        }
        if (action) {
            p.Text(row.label, -hw + 66, y, p.Fit(row.label, 19.0f, 2 * hw - 100.0f), 0x2A5AB0FFu, 0);
            continue;
        }
        // A label may run up to the value's left arrow (the proposal's labels all fit in 240).
        p.Text(row.label, -hw + 66, y, p.Fit(row.label, 19.0f, 2 * hw - 328.0f), kInk, 0);
        const float tx0 = hw - 236, tx1 = hw - 46;
        p.Box(tx0, y + 12, tx1, y - 12, sel ? 0xFFFAE4FFu : 0xFAF0D2FFu, 6.0f, 2.5f);
        p.Text(row.value, (tx0 + tx1) / 2, y, p.Fit(row.value, 16.0f, tx1 - tx0 - 14), kInk, 1);
        const uint32_t arrow = sel ? kRed : 0x968C78FFu;
        p.Tri(tx0 - 18, y, tx0 - 6, y + 8, tx0 - 6, y - 8, arrow);
        p.Tri(tx1 + 18, y, tx1 + 6, y + 8, tx1 + 6, y - 8, arrow);
    }
    // More rows above or below: small arrows at the card's right edge, clear of the page name.
    const uint32_t more = 0x968C78FFu;
    if (first > 0) p.Tri(hw - 38, rowsTop + 12, hw - 22, rowsTop + 12, hw - 30, rowsTop + 22, more);
    if (first + visible < int(rows.size())) p.Tri(hw - 38, y + rowH - 16, hw - 22, y + rowH - 16, hw - 30, y + rowH - 26, more);

    // Above the tape (which reaches nTop + 17), so the tape never covers the line.
    if (st.pageNote) p.Text(st.pageNote, 0, nTop + 30, p.Fit(st.pageNote, 13.0f, 2 * hw - 40), kFoot, 1);

    // The help on an index card, taped on and turned 1.6 degrees: shadow, paper, the red rule
    // under the row's name, then the text, all turned together about the proposal's centre.
    {
        const int firstVtx = pen.list->VtxBuffer.Size;
        p.Box(nx0 + 6, nTop - 6, nx1 + 6, nBottom - 6, 0x00000046u, 6.0f);
        p.Box(nx0, nTop, nx1, nBottom, 0xFFF7C8FFu, 6.0f, 2.2f);
        p.Line(nx0, nTop - 19.3f, nx1, nTop - 19.3f, 0xE67878A0u, 1.5f);
        p.Text(noteTitle, nx0 + 10.4f, nTop - 9.6f, p.Fit(noteTitle, 13.2f, nx1 - nx0 - 24), kRed, 0);
        for (size_t i = 0; i < lines.size(); ++i)
            p.Text(lines[i], nx0 + 10.4f, nTop - 31.0f - float(i) * lineStep, helpSize, kInk, 0);
        const ImVec2 c = p.S(8.6f, (nTop + nBottom) / 2.0f - 6.0f);
        TurnVertices(pen.list, firstVtx, c.x, c.y, 1.6f);
        // The tape, square to the screen, across the note's top edge.
        p.Box(-21.0f, nTop + 17.0f, 38.2f, nTop + 0.6f, 0xFFFFFF78u, 0.0f);
    }

    p.Text(st.footer, 0, bottom + 18, p.Fit(st.footer, 13.0f, 2 * hw - 40), kFoot, 1);
}

} // namespace options_notebook
