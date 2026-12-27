#include "options_touch.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>

// Draws what Compute() placed. The paper, ink, ribbon colours, squiggles and the taped note are
// the Notebook look's (options_notebook.cpp).
namespace options_touch {
namespace {

constexpr uint32_t kInk = 0x18120CFFu, kRed = 0xDC3C28FFu, kFoot = 0x8A7A68FFu, kPaper = 0xFFFCF0FFu,
                   kBlue = 0x2D5AA5FFu, kSwipe = 0xFFEB82FFu, kTag = 0xFAF0D4FFu, kPlate = 0xECE4D6FFu;
constexpr uint32_t kRibbon[] = {0xDC463CFFu, 0x4082DCFFu, 0x5AAA50FFu, 0xF0AA28FFu, 0xAA5ABEFFu, 0x3CAAAAFFu};
constexpr float kHead = 42.0f, kNoteText = 36.0f;

ImU32 Col(uint32_t c) { return IM_COL32(c >> 24, (c >> 16) & 255, (c >> 8) & 255, c & 255); }

} // namespace

void Draw(const Pen& pen, const Layout& l, const State& st, const std::vector<Row>& rows, int pressedRow,
          int pressedPart) {
    const float u = l.u;
    ImDrawList* d = pen.list;
    const int firstVtx = d->VtxBuffer.Size;
    const auto Box = [&](const Rect& r, uint32_t fill, float round, float border = 0.0f, uint32_t ink = kInk) {
        d->AddRectFilled({r.x0, r.y0}, {r.x1, r.y1}, Col(fill), round * u);
        if (border > 0.0f) d->AddRect({r.x0, r.y0}, {r.x1, r.y1}, Col(ink), round * u, 0, border * u);
    };
    const auto Squiggle = [&](float x0, float x1, float y, uint32_t c, float w) {
        ImVec2 pts[256];
        int n = 0;
        for (float x = x0; x <= x1 && n < 256; x += 7.0f * u) pts[n++] = {x, y + 6.0f * u * std::sin((x - x0) / (21.0f * u))};
        if (n > 1) d->AddPolyline(pts, n, Col(c), 0, w * u);
    };
    const auto Fit = [&](const std::string& s, float size, float maxW) {
        const float w = pen.measure(s, size);
        return w > maxW && w > 0.0f ? size * maxW / w : size;
    };

    Box({l.card.x0 + 14 * u, l.card.y0 + 18 * u, l.card.x1 + 14 * u, l.card.y1 + 18 * u}, 0x00000050u, 42);

    // The bookmarks. In the side look they slide sideways, cut off at the strip's ends.
    const bool side = l.look == Look::Side;
    if (side) d->PushClipRect({l.tabStrip.x0 - 4 * u, 0}, {l.tabStrip.x1 + 4 * u, l.card.y0 + 12 * u}, true);
    for (int i = 0; i < int(l.tabs.size()); ++i) {
        const Rect& r = l.tabs[size_t(i)];
        const bool sel = i == st.tab, focus = sel && st.row < 0;
        Box(r, i < st.playerTabs ? kRibbon[i % 6] : 0x968C7DFFu, 16, sel ? 7.0f : 4.0f, focus ? kRed : kInk);
        const float inset = side ? 20.0f * u : 44.0f * u;
        pen.text(st.tabs[i], side ? r.CX() : r.CX() - 8.0f * u, side ? r.CY() - 6.0f * u : r.CY(),
                 Fit(st.tabs[i], (side ? 36.0f : 42.0f) * u, r.W() - inset), 0xFFFFFFFFu, 1, 3.0f * u, kInk);
    }
    if (side) d->PopClipRect();

    // The page: paper, margin and rules, like the pad's Notebook look.
    Box(l.card, kPaper, 42, 13);
    for (float y = l.card.y0 + 150 * u; y < l.card.y1 - 30 * u; y += 65 * u)
        d->AddLine({l.card.x0 + 24 * u, y}, {l.card.x1 - 24 * u, y}, Col(0xAAC8E65Au), 3 * u);
    float titleX = l.card.x0 + 64 * u;
    if (!side) {
        d->AddLine({l.card.x0 + 70 * u, l.card.y0 + 8 * u}, {l.card.x0 + 70 * u, l.card.y1 - 8 * u}, Col(0xE6787896u), 4 * u);
        const Rect tag{l.card.x0 + 36 * u, l.card.y0 - 4 * u, l.card.x0 + 430 * u, l.card.y0 + 106 * u};
        Box(tag, 0xFFD640FFu, 32, 11);
        pen.text("Options", tag.CX(), tag.CY(), 66 * u, 0xFFFFFFFFu, 1, 5 * u, kInk);
        titleX = tag.x1 + 56 * u;
    }
    const std::string page = st.tab >= 0 && st.tab < st.tabCount ? st.tabs[st.tab] : "";
    pen.text(page, titleX, l.card.y0 + 60 * u, 58 * u, kInk, 0, 0, 0);
    Squiggle(titleX, titleX + pen.measure(page, 58 * u) + 14 * u, l.card.y0 + 104 * u, kRed, 6);
    d->AddCircleFilled({l.close.CX(), l.close.CY()}, 48 * u, Col(kRed), 40);
    d->AddCircle({l.close.CX(), l.close.CY()}, 48 * u, Col(kInk), 40, 6 * u);
    for (const float s : {-1.0f, 1.0f})
        d->AddLine({l.close.CX() - 17 * u, l.close.CY() - 17 * u * s}, {l.close.CX() + 17 * u, l.close.CY() + 17 * u * s},
                   Col(0xFFFFFFFFu), 9 * u);

    // The rows, cut off at the list's edges as they scroll.
    d->PushClipRect({l.list.x0 - 36 * u, l.list.y0}, {l.list.x1 + 30 * u, l.list.y1}, true);
    for (int i = 0; i < int(rows.size()) && i < int(l.rows.size()); ++i) {
        const Row& row = rows[size_t(i)];
        const RowPlace& p = l.rows[size_t(i)];
        if (p.row.y1 < l.list.y0 || p.row.y0 > l.list.y1) continue;
        const float cy = p.row.CY();
        if (row.heading) {
            pen.text(row.label, p.row.x0, cy + 4 * u, kHead * u, kBlue, 0, 0, 0);
            Squiggle(p.row.x0, p.row.x0 + pen.measure(row.label, kHead * u) + 8 * u, cy + 34 * u, kBlue, 4);
            continue;
        }
        const bool sel = i == st.row, down = i == pressedRow;
        const bool action = row.value.empty() && row.cellCount == 0;
        if (sel && !action) {
            // The highlighter's swipe, a little crooked.
            d->AddQuadFilled({p.row.x0 - 18 * u, p.row.y0 + 12 * u}, {p.row.x1 + 18 * u, p.row.y0 + 5 * u},
                             {p.row.x1 + 8 * u, p.row.y1 - 6 * u}, {p.row.x0 - 24 * u, p.row.y1 - 10 * u}, Col(kSwipe));
        }
        if (action) {
            Box(p.value, down ? 0xDCD0B8FFu : sel ? kSwipe : kPlate, 26, 5);
            pen.text(row.label, p.value.CX(), cy, Fit(row.label, kLabelSize * u, p.value.W() - 40 * u), kInk, 1, 0, 0);
            continue;
        }
        if (row.cellCount > 0) {
            const float labelW = p.cells[0].x0 - p.row.x0 - 28 * u;
            pen.text(row.label, p.row.x0 + 8 * u, cy, Fit(row.label, 40 * u, labelW), kInk, 0, 0, 0);
            for (int c = 0; c < row.cellCount && c < 3; ++c) {
                const Rect& r = p.cells[c];
                const bool on = sel && c == st.cell, unset = row.cells[c] == "not set";
                Box(r, on ? kPaper : unset ? 0xFAF0D480u : kTag, 18, on ? 7.0f : 4.0f, on ? kRed : unset ? 0x6E6152A0u : kInk);
                const float iconH = 62 * u;
                const float iconW = row.cellTokens[c].empty() || !pen.iconWidth
                                        ? 0.0f
                                        : pen.iconWidth(row.cellTokens[c], row.cellStyle, iconH);
                if (iconW > 0.0f) {
                    const std::string& note = row.cellNotes[c];
                    const float room = r.W() - iconW - 34 * u;
                    const float size = note.empty() ? 0.0f : Fit(note, 28 * u, room);
                    const float noteW = note.empty() ? 0.0f : pen.measure(note, size) + 12 * u;
                    const float x = r.CX() - (iconW + noteW) / 2;
                    pen.icon(row.cellTokens[c], row.cellStyle, x, cy, iconH);
                    if (!note.empty()) pen.text(note, x + iconW + 12 * u, cy, size, kInk, 0, 0, 0);
                } else {
                    pen.text(row.cells[c], r.CX(), cy, Fit(row.cells[c], 36 * u, r.W() - 24 * u), unset ? kFoot : kInk, 1, 0, 0);
                }
            }
            continue;
        }
        pen.text(row.label, p.row.x0 + 8 * u, cy, Fit(row.label, kLabelSize * u, p.value.x0 - p.row.x0 - 44 * u), kInk, 0, 0, 0);
        Box(p.value, down && pressedPart == 0 ? 0xDCD0B8FFu : sel ? kPaper : kTag, 20, 5);
        const float room = row.press ? 40.0f * u : 176.0f * u;
        pen.text(row.value, p.value.CX(), cy, Fit(row.value, 46 * u, p.value.W() - room), kInk, 1, 0, 0);
        if (!row.press) {
            for (const int s : {-1, 1}) {
                const float x = s < 0 ? p.value.x0 + 44 * u : p.value.x1 - 44 * u;
                if (down && pressedPart == s) d->AddCircleFilled({x, cy}, 38 * u, Col(0xF0C850FFu), 32);
                const float f = float(s);
                d->AddTriangleFilled({x + f * 20 * u, cy}, {x - f * 14 * u, cy - 26 * u}, {x - f * 14 * u, cy + 26 * u},
                                     Col(sel ? kRed : kFoot));
            }
        }
    }
    d->PopClipRect();
    if (l.scrollMax > 0.0f) {
        Box(l.track, 0xDCD0B4FFu, 8);
        Box(l.thumb, kFoot, 12);
    }

    if (!l.helpTitle.empty() && !l.helpLines.empty()) {
        // The help on a taped note, turned a little about its middle.
        const int first = d->VtxBuffer.Size;
        Box({l.note.x0 + 12 * u, l.note.y0 + 12 * u, l.note.x1 + 12 * u, l.note.y1 + 12 * u}, 0x00000046u, 14);
        Box(l.note, 0xFFF7C8FFu, 14, 5);
        const float x = l.note.x0 + 28 * u;
        pen.text(l.helpTitle, x, l.note.y0 + 40 * u, Fit(l.helpTitle, kNoteText * u, l.note.W() - 56 * u), kRed, 0, 0, 0);
        d->AddLine({l.note.x0 + 4 * u, l.note.y0 + 74 * u}, {l.note.x1 - 4 * u, l.note.y0 + 74 * u}, Col(0xE67878A0u), 3 * u);
        for (size_t i = 0; i < l.helpLines.size(); ++i)
            pen.text(l.helpLines[i], x, l.note.y0 + 74 * u + (float(i) + 0.72f) * l.helpSize * 1.4f, l.helpSize, kInk, 0, 0, 0);
        const float a = (l.note.W() > 900 * u ? 0.5f : 2.0f) * 3.14159265f / 180.0f, c = std::cos(a), s = std::sin(a);
        const float cx = l.note.CX(), cy = l.note.CY();
        for (int i = first; i < d->VtxBuffer.Size; ++i) {
            ImVec2& v = d->VtxBuffer[i].pos;
            const float dx = v.x - cx, dy = v.y - cy;
            v = {cx + dx * c + dy * s, cy - dx * s + dy * c};
        }
    }

    // It slides in from its own side; what is hit is where it comes to rest.
    if (pen.open < 1.0f) {
        const float off = (1.0f - pen.open) * (1.0f - pen.open) * (side ? l.card.W() + 60 * u : 0.0f);
        const float drop = side ? 0.0f : (1.0f - pen.open) * (1.0f - pen.open) * 200 * u;
        for (int i = firstVtx; i < d->VtxBuffer.Size; ++i) {
            d->VtxBuffer[i].pos.x += off;
            d->VtxBuffer[i].pos.y += drop;
        }
    }

    if (st.promptTitle != nullptr) {
        Box(l.card, 0x0A102890u, 42);
        Box(l.prompt, kPaper, 36, 12);
        pen.text(st.promptTitle, l.prompt.CX(), l.prompt.y0 + 96 * u, Fit(st.promptTitle, 60 * u, l.prompt.W() - 80 * u), kInk, 1, 0, 0);
        for (int i = 0; i < 2; ++i) {
            const Rect& r = i == 0 ? l.promptYes : l.promptNo;
            const bool on = st.promptChoice == i;
            Box(r, on ? 0xFEE685FFu : kPlate, 28, on ? 9.0f : 5.0f, on ? kRed : kInk);
            pen.text(i == 0 ? st.promptYes : st.promptNo, r.CX(), r.CY(), 50 * u, kInk, 1, 0, 0);
        }
    }
}

} // namespace options_touch
