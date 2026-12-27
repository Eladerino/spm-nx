#include "options_touch.h"

#include <algorithm>
#include <cmath>

// Where everything goes and what a finger means; see options_touch.h. The drawing is in
// options_touch_draw.cpp, so this half needs no ImGui. A row is 118 units of a 1080-unit screen,
// about 7 mm on a phone.
namespace options_touch {
namespace {

constexpr float kRowH = 118.0f, kHeadH = 84.0f, kHelp = 36.0f;
constexpr float kSlop = 22.0f;           // a finger moves this far before a tap becomes a drag
constexpr double kRepeatAfter = 0.42, kRepeatEvery = 0.085;

std::vector<std::string> Wrap(const Measure& measure, const std::string& text, float size, float maxW) {
    std::vector<std::string> lines;
    std::string cur;
    size_t i = 0;
    while (i < text.size()) {
        const size_t j = text.find(' ', i);
        const std::string word = text.substr(i, j == std::string::npos ? std::string::npos : j - i);
        i = j == std::string::npos ? text.size() : j + 1;
        if (word.empty()) continue;
        const std::string next = cur.empty() ? word : cur + " " + word;
        if (cur.empty() || measure(next, size) <= maxW) {
            cur = next;
        } else {
            lines.push_back(cur);
            cur = word;
        }
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

Rect Grow(const Rect& r, float by) { return {r.x0 - by, r.y0 - by, r.x1 + by, r.y1 + by}; }

} // namespace

Layout Compute(const Screen& screen, Look look, const State& state, const std::vector<Row>& rows, float scroll,
               float tabScroll, const Measure& measure) {
    Layout l;
    l.look = look;
    const float u = l.u = screen.h / 1080.0f;
    const float left = screen.insetL, right = screen.w - screen.insetR;
    const std::string help = state.row >= 0 && state.row < int(rows.size()) ? rows[size_t(state.row)].help : std::string();
    if (state.row >= 0 && state.row < int(rows.size())) l.helpTitle = rows[size_t(state.row)].label;

    // The help, wrapped to its note: full size while it fits `maxLines`, then smaller.
    const auto layHelp = [&](float width, int maxLines) {
        l.helpSize = kHelp * u;
        l.helpLines = Wrap(measure, help, l.helpSize, width);
        while (int(l.helpLines.size()) > maxLines && l.helpSize > 24.0f * u) {
            l.helpSize -= 2.0f * u;
            l.helpLines = Wrap(measure, help, l.helpSize, width);
        }
    };

    if (look == Look::Full) {
        const float tabsW = 230.0f * u;
        l.card = {left + 60.0f * u + tabsW, 40.0f * u, right - 60.0f * u, 1040.0f * u};
        const float pitch = std::min(116.0f * u, (l.card.H() - 70.0f * u) / float(std::max(1, state.tabCount)));
        for (int i = 0; i < state.tabCount; ++i) {
            const float y = l.card.y0 + 46.0f * u + float(i) * pitch;
            l.tabs.push_back({l.card.x0 - tabsW - (i == state.tab ? 30.0f * u : 0.0f), y, l.card.x0 + 8.0f * u,
                              y + pitch - 8.0f * u});
        }
        // The note sits beside the rows when there is room for both, else under them.
        const bool wide = l.card.W() > 1650.0f * u;
        const float listR = wide ? l.card.x1 - 620.0f * u : l.card.x1 - 80.0f * u;
        float listB = l.card.y1 - 30.0f * u;
        if (wide) {
            l.note = {l.card.x1 - 520.0f * u, l.card.y0 + 200.0f * u, l.card.x1 - 50.0f * u, 0.0f};
            layHelp(l.note.W() - 60.0f * u, 10);
            l.note.y1 = std::min(l.card.y1 - 50.0f * u,
                                 l.note.y0 + 130.0f * u + float(l.helpLines.size()) * l.helpSize * 1.4f);
        } else {
            layHelp(l.card.W() - 240.0f * u, 4);
            l.note = {l.card.x0 + 90.0f * u, 0.0f, l.card.x1 - 90.0f * u, l.card.y1 - 34.0f * u};
            l.note.y0 = l.note.y1 - 100.0f * u - float(l.helpLines.size()) * l.helpSize * 1.4f;
            listB = l.note.y0 - 26.0f * u;
        }
        l.list = {l.card.x0 + 100.0f * u, l.card.y0 + 140.0f * u, listR, listB};
        l.close = {l.card.x1 - 136.0f * u, l.card.y0 + 14.0f * u, l.card.x1 - 24.0f * u, l.card.y0 + 126.0f * u};
    } else {
        const float width = std::min(1240.0f * u, (right - left) * 0.62f);
        l.card = {right - 50.0f * u - width, 144.0f * u, right - 50.0f * u, 1044.0f * u};
        l.tabStrip = {l.card.x0 + 30.0f * u, 24.0f * u, l.card.x1 - 30.0f * u, l.card.y0};
        const float pitch = 194.0f * u;
        l.tabsMax = std::max(0.0f, pitch * float(state.tabCount) - 8.0f * u - l.tabStrip.W());
        const float shift = std::clamp(tabScroll, 0.0f, l.tabsMax);
        for (int i = 0; i < state.tabCount; ++i) {
            const float x = l.tabStrip.x0 + float(i) * pitch - shift;
            l.tabs.push_back({x, (i == state.tab ? 36.0f : 62.0f) * u, x + pitch - 8.0f * u, l.card.y0 + 10.0f * u});
        }
        layHelp(l.card.W() - 180.0f * u, 4);
        l.note = {l.card.x0 + 60.0f * u, 0.0f, l.card.x1 - 60.0f * u, l.card.y1 - 34.0f * u};
        l.note.y0 = l.note.y1 - 100.0f * u - float(std::max<size_t>(1, l.helpLines.size())) * l.helpSize * 1.4f;
        l.list = {l.card.x0 + 50.0f * u, l.card.y0 + 136.0f * u, l.card.x1 - 84.0f * u, l.note.y0 - 26.0f * u};
        l.close = {l.card.x1 - 138.0f * u, l.card.y0 + 16.0f * u, l.card.x1 - 26.0f * u, l.card.y0 + 128.0f * u};
    }

    for (const Row& row : rows) l.contentH += (row.heading ? kHeadH : kRowH) * u;
    l.scrollMax = std::max(0.0f, l.contentH - l.list.H());
    scroll = std::clamp(scroll, 0.0f, l.scrollMax);
    float y = l.list.y0 - scroll;
    const float valueW = std::min(560.0f * u, l.list.W() * 0.44f);
    for (const Row& row : rows) {
        RowPlace p;
        const float h = (row.heading ? kHeadH : kRowH) * u;
        p.row = {l.list.x0, y, l.list.x1, y + h};
        if (!row.heading) {
            const float y0 = y + 12.0f * u, y1 = y + h - 12.0f * u;
            if (row.cellCount > 0) {
                const float gap = 14.0f * u, w = l.list.W() * 0.64f;
                const float each = (w - gap * float(row.cellCount - 1)) / float(row.cellCount);
                for (int c = 0; c < row.cellCount && c < 3; ++c) {
                    const float x0 = l.list.x1 - w + float(c) * (each + gap);
                    p.cells[c] = {x0, y0, x0 + each, y1};
                }
            } else if (row.value.empty()) {
                const float w = std::min(l.list.W(), measure(row.label, kLabelSize * u) + 84.0f * u);
                p.value = {l.list.x0, y0, l.list.x0 + w, y1};
            } else {
                p.value = {l.list.x1 - valueW, y0, l.list.x1, y1};
                if (!row.press) {
                    // The arrows' touch areas run past the box and up to the row's own edges.
                    p.left = {p.value.x0 - 24.0f * u, y, p.value.x0 + valueW * 0.3f, y + h};
                    p.right = {p.value.x1 - valueW * 0.3f, y, p.value.x1 + 24.0f * u, y + h};
                }
            }
        }
        l.rows.push_back(p);
        y += h;
    }
    if (l.scrollMax > 0.0f) {
        l.track = {l.list.x1 + 32.0f * u, l.list.y0, l.list.x1 + 48.0f * u, l.list.y1};
        const float thumbH = std::max(70.0f * u, l.track.H() * l.list.H() / l.contentH);
        const float ty = l.track.y0 + (l.track.H() - thumbH) * scroll / l.scrollMax;
        l.thumb = {l.track.x0 - 4.0f * u, ty, l.track.x1 + 4.0f * u, ty + thumbH};
    }
    if (state.promptTitle != nullptr) {
        const float cx = l.card.CX(), cy = 540.0f * u;
        l.prompt = {cx - 480.0f * u, cy - 190.0f * u, cx + 480.0f * u, cy + 190.0f * u};
        l.promptYes = {l.prompt.x0 + 40.0f * u, cy + 10.0f * u, cx - 20.0f * u, cy + 150.0f * u};
        l.promptNo = {cx + 20.0f * u, cy + 10.0f * u, l.prompt.x1 - 40.0f * u, cy + 150.0f * u};
    }
    return l;
}

void Gestures::Reset() {
    finger_ = -1;
    part_ = None;
    scroll_ = tabScroll_ = fling_ = 0;
    dragging_ = draggingTabs_ = repeated_ = false;
}

void Gestures::ClampScroll(const Layout& layout) {
    const float before = scroll_;
    scroll_ = std::clamp(scroll_, 0.0f, layout.scrollMax);
    if (scroll_ != before) fling_ = 0;
    tabScroll_ = std::clamp(tabScroll_, 0.0f, layout.tabsMax);
}

Gestures::Part Gestures::PartAt(float x, float y, const Layout& l, const std::vector<Row>& rows, int& index,
                                int& cell) const {
    index = -1;
    cell = 0;
    if (l.prompt.W() > 0.0f) return l.promptYes.Has(x, y) ? Yes : l.promptNo.Has(x, y) ? No : None;
    if (l.close.Has(x, y)) return CloseButton;
    if (l.look == Look::Full || l.tabStrip.Has(x, y))
        for (int i = 0; i < int(l.tabs.size()); ++i) {
            Rect r = l.tabs[size_t(i)];
            if (l.look == Look::Side) r.y0 = l.tabStrip.y0;  // the short ribbons answer up to the strip's top
            else r.y0 -= 4 * l.u, r.y1 += 4 * l.u;           // no dead gap between two tabs
            if (r.Has(x, y)) {
                index = i;
                return TabPart;
            }
        }
    if (l.scrollMax > 0.0f && Rect{l.track.x0 - 22 * l.u, l.track.y0, l.track.x1 + 34 * l.u, l.track.y1}.Has(x, y)) return Track;
    if (y >= l.list.y0 && y < l.list.y1 && x >= l.list.x0 - 40 * l.u && x < l.list.x1 + 30 * l.u) {
        for (int i = 0; i < int(l.rows.size()) && i < int(rows.size()); ++i) {
            const RowPlace& p = l.rows[size_t(i)];
            if (y < p.row.y0 || y >= p.row.y1) continue;
            if (rows[size_t(i)].heading) return ListArea;
            index = i;
            for (int c = 0; c < rows[size_t(i)].cellCount && c < 3; ++c)
                if (Grow(p.cells[c], 7 * l.u).Has(x, y)) {
                    cell = c;
                    return CellPart;
                }
            if (p.left.Has(x, y)) return LeftArrow;
            if (p.right.Has(x, y)) return RightArrow;
            if (Rect{p.value.x0, p.row.y0, p.value.x1, p.row.y1}.Has(x, y)) return Value;
            return RowPart;
        }
        return ListArea;
    }
    return None;
}

std::vector<Event> Gestures::Touch(int id, Phase phase, float x, float y, double seconds, const Layout& l,
                                   const std::vector<Row>& rows) {
    std::vector<Event> out;
    if (phase == Phase::Down) {
        if (finger_ >= 0) return out;
        const bool coasting = std::fabs(fling_) > 60.0f * l.u;
        finger_ = id;
        part_ = PartAt(x, y, l, rows, index_, cell_);
        // A touch that catches a coasting list only stops it.
        if (coasting && part_ != Track && part_ != CloseButton && part_ != TabPart) part_ = ListArea;
        label_ = index_ >= 0 && part_ != TabPart && index_ < int(rows.size()) ? rows[size_t(index_)].label : std::string();
        downX_ = x;
        downY_ = lastY_ = y;
        startScroll_ = scroll_;
        startTabScroll_ = tabScroll_;
        downAt_ = lastAt_ = seconds;
        repeatAt_ = seconds + kRepeatAfter;
        dragging_ = draggingTabs_ = repeated_ = false;
        fling_ = 0;
        return out;
    }
    if (id != finger_) return out;
    const float slop = kSlop * l.u;
    if (phase == Phase::Move || phase == Phase::Up) {
        const bool inList = part_ == RowPart || part_ == LeftArrow || part_ == RightArrow || part_ == Value ||
                            part_ == CellPart || part_ == ListArea;
        if (part_ == Track && l.scrollMax > 0.0f) {
            const float span = std::max(1.0f, l.track.H() - l.thumb.H());
            // On the thumb it is dragged; beside it the list jumps there.
            const float grab = std::clamp(downY_ - (l.track.y0 + span * startScroll_ / l.scrollMax), 0.0f, l.thumb.H());
            scroll_ = (y - grab - l.track.y0) / span * l.scrollMax;
            ClampScroll(l);
        } else if (inList && !repeated_ && (dragging_ || std::fabs(y - downY_) > slop)) {
            dragging_ = true;
            scroll_ = startScroll_ - (y - downY_);
            if (seconds > lastAt_) {
                const float v = float((lastY_ - y) / (seconds - lastAt_));
                fling_ = fling_ * 0.4f + v * 0.6f;
            }
            ClampScroll(l);
        } else if (part_ == TabPart && l.look == Look::Side && (draggingTabs_ || std::fabs(x - downX_) > slop)) {
            draggingTabs_ = true;
            tabScroll_ = startTabScroll_ - (x - downX_);
            ClampScroll(l);
        }
        lastY_ = y;
        // A finger that stopped before it lifted does not fling.
        if (phase == Phase::Up && seconds - lastAt_ > 0.08) fling_ = 0;
        lastAt_ = seconds;
    }
    if (phase == Phase::Up && !dragging_ && !draggingTabs_ && !repeated_) {
        int index = -1, cell = 0;
        // Lifted on the same thing it landed on, or the tap is off. A drag past the slop on a
        // button that does not scroll (the close button, the prompt) is caught here too.
        const Part now = PartAt(x, y, l, rows, index, cell);
        const bool sameRow = index_ < 0 || part_ == TabPart ||
                             (index_ < int(rows.size()) && rows[size_t(index_)].label == label_);
        if (now == part_ && index == index_ && cell == cell_ && sameRow) {
            const auto push = [&out](Event::Type type, int i = -1, int arg = 0) { out.push_back({type, i, arg}); };
            switch (part_) {
            case TabPart: push(Event::Tab, index_); break;
            case RowPart: push(Event::Select, index_); break;
            case LeftArrow: push(Event::Step, index_, -1); break;
            case RightArrow: push(Event::Step, index_, 1); break;
            case Value: push(Event::Confirm, index_); break;
            case CellPart: push(Event::Cell, index_, cell_); break;
            case CloseButton: push(Event::Close); break;
            case Yes: push(Event::PromptYes); break;
            case No: push(Event::PromptNo); break;
            default: break;
            }
        }
    }
    if (phase == Phase::Up || phase == Phase::Cancel) {
        if (!dragging_ || phase == Phase::Cancel) fling_ = 0;
        finger_ = -1;
        part_ = None;
        dragging_ = draggingTabs_ = false;
    }
    return out;
}

std::vector<Event> Gestures::Tick(double seconds, const Layout& l, const std::vector<Row>& rows) {
    std::vector<Event> out;
    const float dt = float(std::clamp(seconds - tickAt_, 0.0, 0.1));
    tickAt_ = seconds;
    if (finger_ < 0 && fling_ != 0.0f) {
        scroll_ += fling_ * dt;
        fling_ *= std::exp(-4.0f * dt);
        if (std::fabs(fling_) < 20.0f * l.u) fling_ = 0;
    }
    ClampScroll(l);
    if (finger_ >= 0 && !dragging_ && (part_ == LeftArrow || part_ == RightArrow) && seconds >= repeatAt_ &&
        index_ >= 0 && index_ < int(rows.size()) && rows[size_t(index_)].label == label_) {
        repeated_ = true;
        repeatAt_ = seconds + kRepeatEvery;
        out.push_back({Event::Step, index_, part_ == LeftArrow ? -1 : 1});
    }
    return out;
}

void Gestures::Reveal(int row, const Layout& l) {
    if (row < 0 || row >= int(l.rows.size()) || finger_ >= 0) return;
    const Rect& r = l.rows[size_t(row)].row;
    if (r.y0 < l.list.y0) scroll_ -= l.list.y0 - r.y0;
    else if (r.y1 > l.list.y1) scroll_ += r.y1 - l.list.y1;
    fling_ = 0;
    ClampScroll(l);
}

void Gestures::RevealTab(int tab, const Layout& l) {
    if (l.look != Look::Side || tab < 0 || tab >= int(l.tabs.size()) || finger_ >= 0) return;
    const Rect& r = l.tabs[size_t(tab)];
    if (r.x0 < l.tabStrip.x0) tabScroll_ -= l.tabStrip.x0 - r.x0;
    else if (r.x1 > l.tabStrip.x1) tabScroll_ += r.x1 - l.tabStrip.x1;
    ClampScroll(l);
}

} // namespace options_touch
