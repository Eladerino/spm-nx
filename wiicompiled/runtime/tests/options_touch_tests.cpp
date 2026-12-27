// The touch Options menu's layout and gestures (src/options_touch.cpp), driven the way a finger
// drives them. Both looks run every case, since they are meant to differ only in where things go.
#include "options_touch.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace options_touch;

namespace {
int g_failed = 0, g_checks = 0;
void Check(bool ok, const char* what, const char* where) {
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::printf("FAIL [%s] %s\n", where, what);
    }
}
const char* const kTabs[] = {"Game", "Display", "Sound", "Controls", "Cheats", "Mods", "Developer", "Diagnostics"};
float Measure(const std::string& s, float size) { return float(s.size()) * size * 0.55f; }

Row Choice(const char* label) { Row r; r.label = label; r.value = "On"; r.help = "What it does."; return r; }
Row Button(const char* label) { Row r; r.label = label; return r; }
Row Heading(const char* label) { Row r; r.label = label; r.heading = true; return r; }
Row Slots(const char* label, int n) { Row r; r.label = label; r.cellCount = n; return r; }

struct Rig {
    Look look;
    Screen screen;
    State state;
    std::vector<Row> rows;
    Gestures g;
    double now = 0;
    std::string where;
    Layout L() { return Compute(screen, look, state, rows, g.Scroll(), g.TabScroll(), Measure); }
    std::vector<Event> Do(Phase p, float x, float y, int id = 1) { return g.Touch(id, p, x, y, now += 0.016, L(), rows); }
    std::vector<Event> Tap(float x, float y) {
        auto a = Do(Phase::Down, x, y);
        auto b = Do(Phase::Up, x, y);
        a.insert(a.end(), b.begin(), b.end());
        return a;
    }
    bool Is(const std::vector<Event>& e, Event::Type t, int index = -1, int arg = 0) {
        return e.size() == 1 && e[0].type == t && e[0].index == index && e[0].arg == arg;
    }
};

void Run(Rig base) {
    const char* w = base.where.c_str();
    const auto fresh = [&base] { Rig r = base; return r; };
    {
        Rig r = fresh();
        const Layout l = r.L();
        Check(l.card.x0 >= r.screen.insetL && l.card.x1 <= r.screen.w - r.screen.insetR, "card clears the cutout", w);
        Check(l.card.y0 >= 0 && l.card.y1 <= r.screen.h, "card on screen", w);
        Check(l.list.H() > 3 * 118 * l.u, "at least three rows show", w);
        Check(l.close.W() >= 100 * l.u, "close is finger sized", w);
        Check(!l.close.Has(l.list.x0, l.list.y0) && l.close.y1 <= l.list.y0, "close clear of the rows", w);
        Check(l.note.y0 >= l.list.y1 || l.note.x0 >= l.track.x1, "note clear of the rows", w);
        Check(l.note.y1 <= l.card.y1 && l.note.x1 <= l.card.x1, "note inside the card", w);
        for (size_t i = 0; i < l.rows.size(); ++i) {
            const RowPlace& p = l.rows[i];
            Check(p.value.x1 <= l.list.x1 + 0.5f, "value inside the list", w);
            if (r.rows[i].cellCount) Check(p.cells[r.rows[i].cellCount - 1].x1 <= l.list.x1 + 0.5f, "slots inside", w);
        }
        for (const Rect& t : l.tabs) Check(t.H() > 70 * l.u && t.W() > 150 * l.u, "tab is finger sized", w);
    }
    {   // Every control answers with its own event.
        Rig r = fresh();
        const Layout l = r.L();
        Check(r.Is(r.Tap(l.rows[1].row.x0 + 30, l.rows[1].row.CY()), Event::Select, 1), "label selects", w);
        Check(r.Is(r.Tap(l.rows[1].left.x0 + 30 * l.u, l.rows[1].row.CY()), Event::Step, 1, -1), "left arrow", w);
        Check(r.Is(r.Tap(l.rows[1].right.x1 - 30 * l.u, l.rows[1].row.CY()), Event::Step, 1, 1), "right arrow", w);
        Check(r.Is(r.Tap(l.rows[1].value.CX(), l.rows[1].row.CY()), Event::Confirm, 1), "value confirms", w);
        Check(r.Is(r.Tap(l.rows[2].value.CX(), l.rows[2].row.CY()), Event::Confirm, 2), "button runs", w);
        Check(r.Is(r.Tap(l.rows[3].cells[1].CX(), l.rows[3].row.CY()), Event::Cell, 3, 1), "slot picks", w);
        Check(r.Tap(l.rows[0].row.x0 + 30, l.rows[0].row.CY()).empty(), "heading does nothing", w);
        Check(r.Is(r.Tap(l.close.CX(), l.close.CY()), Event::Close), "close", w);
        Check(r.Is(r.Tap(l.tabs[2].CX(), l.tabs[2].CY()), Event::Tab, 2), "tab", w);
        Check(r.Tap(l.card.x0 - 280 * l.u, 1060 * l.u).empty(), "outside does nothing", w);
    }
    {   // Slide off cancels; so does the system taking the finger.
        Rig r = fresh();
        const Layout l = r.L();
        r.Do(Phase::Down, l.close.CX(), l.close.CY());
        r.Do(Phase::Move, l.close.CX() - 300 * l.u, l.close.CY());
        Check(r.Do(Phase::Up, l.close.CX() - 300 * l.u, l.close.CY()).empty(), "slide off close", w);
        r.Do(Phase::Down, l.rows[1].value.CX(), l.rows[1].row.CY());
        Check(r.Do(Phase::Cancel, 0, 0).empty(), "cancel", w);
        Check(r.Is(r.Tap(l.rows[1].value.CX(), l.rows[1].row.CY()), Event::Confirm, 1), "next tap still works", w);
        r.Do(Phase::Down, l.rows[1].left.x0 + 30 * l.u, l.rows[1].row.CY());
        Check(r.Do(Phase::Up, l.rows[1].row.x0 + 20, l.rows[1].row.CY()).empty(), "arrow to label", w);
    }
    {   // A drag scrolls and never presses what it started on, and it flings.
        Rig r = fresh();
        Layout l = r.L();
        const float x = l.rows[1].value.CX(), y = l.list.y1 - 40 * l.u;
        r.Do(Phase::Down, x, y);
        std::vector<Event> e;
        for (int i = 1; i <= 8; ++i) { auto a = r.Do(Phase::Move, x, y - 40.0f * l.u * float(i)); e.insert(e.end(), a.begin(), a.end()); }
        auto up = r.Do(Phase::Up, x, y - 320 * l.u);
        e.insert(e.end(), up.begin(), up.end());
        Check(e.empty(), "drag presses nothing", w);
        Check(std::fabs(r.g.Scroll() - std::min(320 * l.u, l.scrollMax)) < 1.0f, "list follows the finger", w);
        const float at = r.g.Scroll();
        for (int i = 0; i < 4; ++i) r.g.Tick(r.now += 0.016, r.L(), r.rows);
        Check(r.g.Scroll() > at || at >= l.scrollMax - 1, "fling coasts", w);
        for (int i = 0; i < 400; ++i) r.g.Tick(r.now += 0.016, r.L(), r.rows);
        Check(r.g.Scroll() <= r.L().scrollMax, "never past the end", w);
        const float rest = r.g.Scroll();
        r.g.Tick(r.now += 0.016, r.L(), r.rows);
        Check(r.g.Scroll() == rest, "comes to rest", w);
        // The bottom row can be reached and used.
        r.g.Reveal(int(r.rows.size()) - 1, r.L());
        l = r.L();
        const Rect& last = l.rows.back().value;
        Check(l.rows.back().row.y1 <= l.list.y1 + 1, "last row in view", w);
        Check(r.Is(r.Tap(last.CX(), last.CY()), Event::Confirm, int(r.rows.size()) - 1), "last row works", w);
    }
    {   // A held arrow repeats, and lifting it adds nothing.
        Rig r = fresh();
        const Layout l = r.L();
        r.Do(Phase::Down, l.rows[1].right.x1 - 30 * l.u, l.rows[1].row.CY());
        int steps = 0;
        for (int i = 0; i < 60; ++i) for (const Event& e : r.g.Tick(r.now += 0.016, l, r.rows)) steps += e.type == Event::Step && e.arg == 1;
        Check(steps >= 5 && steps <= 9, "held arrow repeats", w);
        Check(r.Do(Phase::Up, l.rows[1].right.x1 - 30 * l.u, l.rows[1].row.CY()).empty(), "no extra step", w);
    }
    {   // One finger at a time; the scroll strip drags; rows that change under a finger do nothing.
        Rig r = fresh();
        const Layout l = r.L();
        r.Do(Phase::Down, l.rows[1].value.CX(), l.rows[1].row.CY(), 1);
        Check(r.Do(Phase::Down, l.close.CX(), l.close.CY(), 2).empty() && r.Do(Phase::Up, l.close.CX(), l.close.CY(), 2).empty(),
              "second finger ignored", w);
        r.rows[1].label = "Something else";
        Check(r.Do(Phase::Up, l.rows[1].value.CX(), l.rows[1].row.CY(), 1).empty(), "changed row ignored", w);
        r.Do(Phase::Down, l.thumb.CX(), l.thumb.CY());
        r.Do(Phase::Move, l.thumb.CX(), l.track.y1 + 200);
        r.Do(Phase::Up, l.thumb.CX(), l.track.y1 + 200);
        Check(std::fabs(r.g.Scroll() - l.scrollMax) < 1.0f, "strip reaches the end", w);
    }
    {   // Every tab can be reached; in the side look by dragging the strip.
        Rig r = fresh();
        r.g.RevealTab(7, r.L());
        const Layout l = r.L();
        Check(r.Is(r.Tap(l.tabs[7].CX(), l.tabs[7].CY()), Event::Tab, 7), "last tab", w);
        if (r.look == Look::Side) {
            Rig s = fresh();
            const Layout m = s.L();
            Check(m.tabsMax > 0, "strip scrolls", w);
            s.Do(Phase::Down, m.tabs[2].CX(), m.tabs[2].CY());
            s.Do(Phase::Move, m.tabs[2].CX() - 500 * m.u, m.tabs[2].CY());
            Check(s.Do(Phase::Up, m.tabs[2].CX() - 500 * m.u, m.tabs[2].CY()).empty(), "tab drag presses nothing", w);
            Check(s.g.TabScroll() > 0, "tab drag scrolls", w);
        }
    }
    {   // A yes/no card takes every touch.
        Rig r = fresh();
        r.state.promptTitle = "Reset all settings?";
        r.state.promptYes = "Reset";
        r.state.promptNo = "Cancel";
        const Layout l = r.L();
        Check(r.Is(r.Tap(l.promptYes.CX(), l.promptYes.CY()), Event::PromptYes), "yes", w);
        Check(r.Is(r.Tap(l.promptNo.CX(), l.promptNo.CY()), Event::PromptNo), "no", w);
        Check(r.Tap(l.close.CX(), l.close.CY()).empty(), "menu behind it is dead", w);
        Check(l.prompt.x0 >= 0 && l.prompt.x1 <= r.screen.w, "prompt on screen", w);
    }
}
} // namespace

int main() {
    const struct { const char* name; Screen s; } screens[] = {
        {"20:9 phone", {2340, 1080, 90, 0}}, {"16:9 phone", {1920, 1080, 0, 0}},
        {"720p phone", {1600, 720, 60, 60}}, {"tablet", {2560, 1600, 0, 0}}, {"4:3 tablet", {2048, 1536, 0, 0}}};
    for (const auto& screen : screens)
        for (const Look look : {Look::Side, Look::Full}) {
            Rig r{};
            r.look = look;
            r.screen = screen.s;
            r.where = std::string(screen.name) + (look == Look::Side ? ", side" : ", full");
            r.state.tabs = kTabs;
            r.state.tabCount = 8;
            r.state.row = 1;
            r.rows = {Heading("Picture"), Choice("Resolution"), Button("Save game"), Slots("Jump", 2)};
            for (int i = 0; i < 14; ++i) r.rows.push_back(Choice(("Row " + std::to_string(i)).c_str()));
            r.rows.push_back(Button("Last"));
            Run(r);
        }
    std::printf("options_touch: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
