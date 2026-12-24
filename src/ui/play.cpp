#include <pxs/ui/play.h>

#include "arrows.h"
#include "look.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace pxs::ui {
namespace {

// The largest square in the middle of r
Rect square(Rect r)
{
    const double d = std::max(0., std::min(r.w, r.h));
    return {r.center().x - d / 2, r.center().y - d / 2, d, d};
}

Point around(Point c, double radius, double turn)
{
    const double a = 2 * kPi * turn;
    return {c.x + radius * std::sin(a), c.y - radius * std::cos(a)};
}

double wrapped(double turn) { return turn - std::floor(turn); }

} // namespace

// --- RangeSlider

void RangeSlider::setRange(double min, double max)
{
    for (Number *n : {&low, &high}) n->setRange(min, max);
    low.defaultValue = low.range.min;
    high.defaultValue = high.range.max;
    set(low.defaultValue, high.defaultValue);
}

void RangeSlider::set(double lo, double hi)
{
    if (!std::isfinite(lo) || !std::isfinite(hi)) return;
    low.setValue(std::min(lo, hi));
    high.setValue(std::max(lo, hi));
}

Point RangeSlider::at(Part part) const
{
    const Rect b = body(label);
    const double t = part == Part::High ? high.toTravel(high.value()) : low.toTravel(low.value());
    const double length = std::max(0., (vertical ? b.h : b.w) - 2 * kInset);
    return vertical ? Point{b.center().x, b.bottom() - kInset - t * length} : Point{b.x + kInset + t * length, b.center().y};
}

double RangeSlider::travelAt(Point p) const
{
    const Rect b = body(label);
    return ((vertical ? b.bottom() - p.y : p.x - b.x) - kInset) / std::max(1., (vertical ? b.h : b.w) - 2 * kInset);
}

RangeSlider::Part RangeSlider::partAt(double t) const
{
    const Rect b = body(label);
    const double lo = low.toTravel(low.value()), hi = high.toTravel(high.value());
    const double reach = kReach / std::max(1., (vertical ? b.h : b.w) - 2 * kInset);
    const double toLow = std::abs(t - lo), toHigh = std::abs(t - hi);
    if (t > lo && t < hi && toLow > reach && toHigh > reach) return Part::Both;
    if (toLow == toHigh) return t > hi || (t == hi && hi < 1) ? Part::High : Part::Low; // one on the other: the one that can go there
    return toLow < toHigh ? Part::Low : Part::High;
}

bool RangeSlider::put(double lo, double hi)
{
    const double span = std::clamp(minSpan, 0., high.range.max - high.range.min);
    bool changed = false;
    if (m_part == Part::Both) { // as wide as it was: stopped by the ends, not squeezed
        const double by = std::clamp(lo - m_baseLow, -m_baseLow, 1 - m_baseHigh);
        changed = low.edit(low.fromTravel(m_baseLow + by));
        changed = high.edit(high.fromTravel(m_baseHigh + by)) || changed;
    } else if (m_part == Part::Low) {
        changed = low.edit(std::min(low.fromTravel(lo), high.value() - span));
    } else {
        changed = high.edit(std::max(high.fromTravel(hi), low.value() + span));
    }
    return changed;
}

bool RangeSlider::press(Point p, Modifiers m)
{
    if (isEditing() || !editable() || !body(label).contains(p)) return false;
    const double t = travelAt(p);
    m_part = partAt(t);
    m_pressLow = low.value();
    m_pressHigh = high.value();
    m_from = m_last = t;
    m_speed = m.speed();
    begin(m.pointer);
    m_baseLow = low.toTravel(m_pressLow);
    m_baseHigh = high.toTravel(m_pressHigh);
    const Point handle = at(m_part);
    const double away = vertical ? std::abs(p.y - handle.y) : std::abs(p.x - handle.x);
    if (m_part != Part::Both && away > kReach) { // beside them: the nearest comes
        if (put(t, t)) update();
        m_baseLow = low.toTravel(low.value());
        m_baseHigh = high.toTravel(high.value());
    }
    return true;
}

bool RangeSlider::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    if (m.speed() != m_speed) { // from here on, faster or slower: nothing jumps
        m_speed = m.speed();
        m_from = m_last;
        m_baseLow = low.toTravel(low.value());
        m_baseHigh = high.toTravel(high.value());
    }
    m_last = travelAt(p);
    const double d = (m_last - m_from) * m_speed;
    if (put(m_baseLow + d, m_baseHigh + d)) update();
    return true;
}

bool RangeSlider::doubleClick(Point p, Modifiers)
{
    return body(label).contains(p) && resetToDefault();
}

bool RangeSlider::key(Key k, Modifiers m)
{
    if (k == Key::Escape) return cancel();
    if (isEditing() || !editable()) return false;
    if (k == Key::Reset) return resetToDefault();
    const int dir = direction(k);
    if (!dir) return false;
    if ((k == Key::Up || k == Key::Down) != vertical) {
        m_part = m_part == Part::Low ? Part::High : Part::Low;
        return true;
    }
    if (m_part == Part::Both) m_part = Part::Low;
    instant([&] {
        Number &n = m_part == Part::Low ? low : high;
        const double span = std::max(0., minSpan);
        const double before = n.value();
        nudge(n, dir, m.speed());
        const double v = m_part == Part::Low ? std::min(n.value(), std::max(n.range.min, high.value() - span))
                                             : std::max(n.value(), std::min(n.range.max, low.value() + span));
        if (v != n.value()) n.setValue(v);
        if (n.value() != before) update();
    });
    return true;
}

bool RangeSlider::wheel(Point p, double steps, Modifiers m)
{
    if (isEditing() || !editable() || !body(label).contains(p)) return false;
    m_part = partAt(travelAt(p));
    if (m_part == Part::Both) m_part = travelAt(p) * 2 < low.toTravel(low.value()) + high.toTravel(high.value()) ? Part::Low : Part::High;
    const int n = notches(steps);
    const Key k = vertical ? (n > 0 ? Key::Up : Key::Down) : (n > 0 ? Key::Right : Key::Left);
    for (int i = 0; i < std::abs(n); ++i) key(k, m);
    return true;
}

void RangeSlider::restore()
{
    low.setValue(m_pressLow);
    high.setValue(m_pressHigh);
}

void RangeSlider::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect b = body(label);
    if ((vertical ? b.h : b.w) < 2 * kInset + 4 || (vertical ? b.w : b.h) < 12) return;
    if (!label.empty()) {
        out.text({m_bounds.x + 2, m_bounds.y, m_bounds.w * 0.45, 16}, label, l.theme.caption, l.muted, Align::Left, Weight::Bold);
        out.value({m_bounds.x + m_bounds.w * 0.45, m_bounds.y, m_bounds.w * 0.55 - 2, 16}, low.text() + " \xE2\x80\x93 " + high.text(),
                  l.theme.caption, l.text, Align::Right);
    }
    const Point a = vertical ? Point{b.center().x, b.bottom() - kInset} : Point{b.x + kInset, b.center().y};
    const Point z = vertical ? Point{b.center().x, b.y + kInset} : Point{b.right() - kInset, b.center().y};
    groove(out, l, a, z, at(Part::Low), at(Part::High));
    for (const Part part : {Part::Low, Part::High}) {
        const bool hot = isEditing() && (m_part == part || m_part == Part::Both);
        cap(out, l, *this, at(part), hot ? kHotCap : kCap, l.accent, hot);
        if (focused && m_part == part) out.arc(at(part), kCap + 3, 0, 2 * kPi, 1.5, l.accent.alpha(0.9));
    }
    if (focused) ring(out, l, b, kCorner);
}

// --- Turning

double Turning::turnAt(Point c, Point p) { return wrapped(std::atan2(p.x - c.x, c.y - p.y) / (2 * kPi)); }

double Turning::turned(Point c, Point p)
{
    const double at = turnAt(c, p), d = at - m_at;
    m_at = at;
    return d - std::round(d);
}

// --- AngleDial

AngleDial::AngleDial()
{
    value.setRange(0, 360);
    value.decimals = 0;
    value.suffix = "\xC2\xB0";
}

Rect AngleDial::dialRect() const { return square(body(label)); }

Rect AngleDial::textRect() const
{
    const Rect d = dialRect();
    return {d.center().x - d.w * 0.24, d.center().y - 12, d.w * 0.48, 24};
}

bool AngleDial::turnTo(double turn)
{
    m_turn = wrapped(turn);
    const double before = value.value();
    value.edit(value.fromTravel(m_turn));
    if (value.value() >= value.range.max) value.setValue(value.range.min); // the same angle, one name
    return value.value() != before;
}

bool AngleDial::press(Point p, Modifiers m)
{
    const Rect d = dialRect();
    if (isEditing() || !editable() || !d.contains(p)) return false;
    m_pressValue = value.value();
    m_turn = value.toTravel(m_pressValue);
    m_hand.start(d.center(), p);
    begin(m.pointer);
    // From its middle it is turned from where it is; anywhere else the hand goes there
    if (!textRect().contains(p) && turnTo(Turning::turnAt(d.center(), p))) update();
    return true;
}

bool AngleDial::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    if (turnTo(m_turn + m_hand.turned(dialRect().center(), p) * m.speed())) update();
    return true;
}

bool AngleDial::doubleClick(Point p, Modifiers) { return dialRect().contains(p) && resetToDefault(); }

bool AngleDial::key(Key k, Modifiers m)
{
    if (k == Key::Escape) return cancel();
    if (isEditing() || !editable()) return false;
    if (k == Key::Reset) return resetToDefault();
    const int dir = direction(k);
    if (!dir) return false;
    const double span = value.range.max - value.range.min;
    const double step = value.step > 0 ? value.step : span / 360 * std::max(m.speed(), value.decimals > 0 ? 0.1 : 1.);
    instant([&] {
        if (turnTo(value.toTravel(value.value()) + dir * step / span)) update();
    });
    return true;
}

bool AngleDial::wheel(Point p, double steps, Modifiers m) { return dialRect().contains(p) && wheelKeys(steps, m); }

void AngleDial::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Theme &t = l.theme;
    const Rect d = dialRect();
    const Point c = d.center();
    const double r = d.w / 2 - 6;
    if (r < 14) return;
    caption(out, l, m_bounds, label);
    slab(out, l, {c.x - r, c.y - r, 2 * r, 2 * r}, r);
    out.arc(c, r - 0.5, 0, 2 * kPi, 1, edge(l, *this));
    for (int i = 0; i < 12; ++i) {
        const double in = i % 3 == 0 ? 10 : 6;
        out.line(around(c, r - 3, i / 12.), around(c, r - in, i / 12.), i % 3 == 0 ? 1.6 : 1, t.muted.alpha(i % 3 == 0 ? 0.8 : 0.45));
    }
    const Point hand = around(c, r - 14, value.toTravel(value.value()));
    const Point from = around(c, std::min(r * 0.45, r - 14), value.toTravel(value.value()));
    out.line(from, hand, 8, l.accent.alpha(0.2 * l.halo));
    out.line(from, hand, 3, l.accent);
    cap(out, l, *this, hand, isEditing() ? 10 : 8, l.accent, isEditing());
    out.value(textRect(), value.text(), std::min(22., r * 0.36), l.text);
    if (focused) out.arc(c, r + 4, 0, 2 * kPi, 1.5, l.accent.alpha(0.9));
}

// --- JogWheel

Rect JogWheel::wheelRect() const { return square(body(label)); }

bool JogWheel::press(Point p, Modifiers m)
{
    if (isEditing() || !editable() || !wheelRect().contains(p)) return false;
    m_before = position;
    m_hand.start(wheelRect().center(), p);
    begin(m.pointer);
    return true;
}

bool JogWheel::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    const double before = position;
    position += m_hand.turned(wheelRect().center(), p) * m.speed();
    if (position == before) return true;
    if (detents > 0 && std::floor(position * detents) != std::floor(before * detents)) haptic(Haptic::Tick);
    update();
    return true;
}

bool JogWheel::key(Key k, Modifiers m)
{
    if (k == Key::Escape) return cancel();
    if (k == Key::Reset) return resetToDefault();
    const int dir = direction(k);
    if (isEditing() || !editable() || !dir) return false;
    instant([&] {
        position += dir * m.speed() / std::max(1, detents > 0 ? detents : 24);
        update();
    });
    return true;
}

bool JogWheel::wheel(Point p, double steps, Modifiers m) { return wheelRect().contains(p) && wheelKeys(steps, m); }

bool JogWheel::resetToDefault()
{
    if (isEditing() || !editable()) return false;
    instant([&] {
        if (position == 0) return;
        position = 0;
        update();
    });
    return true;
}

void JogWheel::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Theme &t = l.theme;
    const Rect d = wheelRect();
    const Point c = d.center();
    const double r = d.w / 2 - 6;
    if (r < 14) return;
    caption(out, l, m_bounds, label);
    const double turn = wrapped(position);
    circleShadow(out, c, r, t.shadow, enabled ? 1 : 0.3);
    out.fillCircle(c, r, Paint::linear({c.x, c.y - r}, {c.x, c.y + r}, t.light, t.dark.mix(t.button, 0.5)));
    out.fillCircle(c, r - 2, Paint::radial({c.x, c.y - r * 0.5}, r * 1.8, t.button.mix(t.light, hovered || isEditing() ? 0.7 : 0.35), t.base));
    const int marks = std::clamp(detents, 0, 96);
    for (int i = 0; i < marks; ++i)
        out.line(around(c, r - 3, turn + static_cast<double>(i) / marks), around(c, r - 8, turn + static_cast<double>(i) / marks), 1.2,
                 t.muted.alpha(0.55));
    out.arc(c, r * 0.36, 0, 2 * kPi, 1, t.light.alpha(0.7));
    const Point dimple = around(c, r * 0.64, turn); // where a finger rests
    const double hole = r * 0.17;
    out.fillCircle(dimple, hole, t.dark.mix(t.window, 0.3));
    out.arc(dimple, hole, 0, 2 * kPi, 2, l.accent.alpha(isEditing() ? 1 : 0.75));
    out.arc(c, r - 0.5, 0, 2 * kPi, 1, edge(l, *this));
    if (focused) out.arc(c, r + 4, 0, 2 * kPi, 1.5, l.accent.alpha(0.9));
}

// --- StepGrid

void StepGrid::resize(std::size_t rows, std::size_t columns)
{
    rows = std::clamp<std::size_t>(rows, 1, kMaxRows);
    columns = std::clamp<std::size_t>(columns, 1, kMaxColumns);
    if (rows == m_rows && columns == m_columns) return;
    cancel();
    std::vector<bool> cells(rows * columns, false);
    for (std::size_t r = 0; r < std::min(rows, m_rows); ++r)
        for (std::size_t c = 0; c < std::min(columns, m_columns); ++c) cells[r * columns + c] = m_cells[r * m_columns + c];
    m_cells = std::move(cells);
    m_rows = rows;
    m_columns = columns;
    m_current = {std::min(m_current.row, rows - 1), std::min(m_current.column, columns - 1)};
}

bool StepGrid::on(std::size_t row, std::size_t column) const
{
    return row < m_rows && column < m_columns && m_cells[row * m_columns + column];
}

void StepGrid::set(std::size_t row, std::size_t column, bool value)
{
    if (row >= m_rows || column >= m_columns) return;
    m_cells[row * m_columns + column] = value;
}

Rect StepGrid::cellRect(std::size_t row, std::size_t column) const
{
    const Rect b = body(label);
    const double w = b.w / static_cast<double>(m_columns), h = b.h / static_cast<double>(m_rows);
    const double gap = std::min({kGap, w / 4, h / 4});
    return {b.x + w * static_cast<double>(column) + gap / 2, b.y + h * static_cast<double>(row) + gap / 2, w - gap, h - gap};
}

StepGrid::Cell StepGrid::cellAt(Point p) const
{
    const Rect b = body(label);
    const auto part = [](double at, double length, std::size_t n) {
        const double f = std::clamp(at / std::max(1., length), 0., 1.);
        return std::min(n - 1, static_cast<std::size_t>(f * static_cast<double>(n)));
    };
    return {part(p.y - b.y, b.h, m_rows), part(p.x - b.x, b.w, m_columns)};
}

bool StepGrid::write(Cell c)
{
    m_current = c;
    if (on(c.row, c.column) == m_writes) return false;
    if (single && m_writes)
        for (std::size_t r = 0; r < m_rows; ++r) set(r, c.column, false);
    set(c.row, c.column, m_writes);
    return true;
}

bool StepGrid::press(Point p, Modifiers m)
{
    if (isEditing() || !editable() || !body(label).contains(p)) return false;
    m_before = m_cells;
    m_last = p;
    const Cell c = cellAt(p);
    m_writes = !on(c.row, c.column);
    begin(m.pointer);
    haptic(Haptic::Tick);
    if (write(c)) update();
    return true;
}

bool StepGrid::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    // every cell on the way: a quick hand skips none
    const Rect cell = cellRect(0, 0);
    const double way = std::max(std::abs(p.x - m_last.x), std::abs(p.y - m_last.y));
    const int steps = std::clamp(static_cast<int>(way / std::max(1., std::min(cell.w, cell.h) / 2)) + 1, 1, 512);
    bool changed = false;
    for (int i = 1; i <= steps; ++i) {
        const double f = static_cast<double>(i) / steps;
        changed = write(cellAt({m_last.x + (p.x - m_last.x) * f, m_last.y + (p.y - m_last.y) * f})) || changed;
    }
    m_last = p;
    if (changed) update();
    return true;
}

bool StepGrid::key(Key k, Modifiers)
{
    if (k == Key::Escape) return cancel();
    if (isEditing() || !editable()) return false;
    Cell &c = m_current;
    switch (k) {
    case Key::Left: c.column -= c.column > 0 ? 1 : 0; return true;
    case Key::Right: c.column += c.column + 1 < m_columns ? 1 : 0; return true;
    case Key::Up: c.row -= c.row > 0 ? 1 : 0; return true;
    case Key::Down: c.row += c.row + 1 < m_rows ? 1 : 0; return true;
    case Key::Activate:
        instant([&] {
            m_writes = !on(c.row, c.column);
            if (write(c)) update();
        });
        return true;
    default: return false;
    }
}

void StepGrid::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Theme &t = l.theme;
    const Rect b = body(label);
    if (b.w < 16 || b.h < 12) return;
    caption(out, l, m_bounds, label);
    for (std::size_t r = 0; r < m_rows; ++r)
        for (std::size_t c = 0; c < m_columns; ++c) {
            const Rect cell = cellRect(r, c);
            const double radius = std::min({kSmallCorner, cell.w / 2, cell.h / 2});
            const bool plays = playhead == static_cast<int>(c), lit = on(r, c);
            const bool shaded = group > 0 && (c / static_cast<std::size_t>(group)) % 2 == 1;
            Color fill = t.dark.mix(t.light, shaded ? 0.95 : 0.6);
            if (lit) fill = plays ? l.accent.mix(kWhite, 0.45) : l.accent;
            else if (plays) fill = fill.mix(l.accent, 0.3);
            if (lit && plays) out.fillRect(cell.inset(-2), radius + 2, l.accent.alpha(0.35));
            out.fillRect(cell, radius, fill);
            if (focused && m_current == Cell{r, c}) out.strokeRect(cell.inset(-1), radius + 1, 2, l.text);
        }
    if (focused) ring(out, l, b, kSmallCorner);
}

// --- Keys

bool Keys::held(std::size_t i) const
{
    return std::any_of(m_fingers.begin(), m_fingers.end(), [i](const auto &f) { return f.second == static_cast<int>(i); });
}

void Keys::set(std::size_t i, double level)
{
    if (i >= count() || held(i) || !std::isfinite(level)) return;
    if (m_levels.size() <= i) m_levels.resize(i + 1);
    m_levels[i] = std::clamp(level, 0., 1.);
}

void Keys::change(std::size_t i, double level)
{
    if (m_levels.size() <= i) m_levels.resize(i + 1);
    m_levels[i] = level;
    m_changed = i;
    update();
}

void Keys::lift(int pointer)
{
    const auto it = m_fingers.find(pointer);
    if (it == m_fingers.end()) return;
    const int i = it->second;
    it->second = -1;
    if (i >= 0 && !held(static_cast<std::size_t>(i))) change(static_cast<std::size_t>(i), 0);
}

bool Keys::press(Point p, Modifiers m)
{
    const int i = keyAt(p);
    if (!editable() || i < 0 || m_fingers.count(m.pointer)) return false;
    if (m_fingers.empty()) begin(m.pointer);
    const auto k = static_cast<std::size_t>(i);
    const bool taken = held(k);
    m_fingers[m.pointer] = i;
    m_current = k;
    if (taken) return true; // two fingers on one key: it is down once
    haptic(Haptic::Tick);
    change(k, velocity ? std::clamp(strength(k, p), 0.05, 1.) : 1);
    return true;
}

bool Keys::move(Point p, Modifiers m)
{
    const auto it = m_fingers.find(m.pointer);
    if (it == m_fingers.end() || !std::isfinite(p.x) || !std::isfinite(p.y)) return false;
    if (!editable()) return cancel(), false;
    if (!glides()) return true;
    const int i = keyAt(p);
    if (i == it->second) return true;
    lift(m.pointer);
    if (i < 0 || !m_fingers.count(m.pointer)) return true; // beside them, or its host let go of them all
    const auto k = static_cast<std::size_t>(i);
    const bool taken = held(k);
    m_fingers[m.pointer] = i;
    m_current = k;
    if (!taken) change(k, velocity ? std::clamp(strength(k, p), 0.05, 1.) : 1);
    return true;
}

bool Keys::release(Modifiers m)
{
    if (!m_fingers.count(m.pointer)) return false;
    lift(m.pointer);
    m_fingers.erase(m.pointer);
    if (m_fingers.empty()) end();
    return true;
}

bool Keys::cancel()
{
    if (m_fingers.empty()) return false;
    while (!m_fingers.empty()) { // each one told, so that no note stays on
        const int pointer = m_fingers.begin()->first;
        lift(pointer);
        m_fingers.erase(pointer);
    }
    return Control::cancel();
}

bool Keys::key(Key k, Modifiers)
{
    if (k == Key::Escape) return cancel();
    const std::size_t n = count();
    if (!m_fingers.empty() || !editable() || n == 0) return false;
    m_current = std::min(m_current, n - 1);
    const std::size_t across = acrossRows();
    switch (k) {
    case Key::Left: m_current -= m_current > 0 ? 1 : 0; return true;
    case Key::Right: m_current += m_current + 1 < n ? 1 : 0; return true;
    case Key::Up: m_current -= m_current >= across ? across : 0; return true;
    case Key::Down: m_current += m_current + across < n ? across : 0; return true;
    case Key::Activate:
        instant([&] {
            change(m_current, 1);
            change(m_current, 0);
        });
        return true;
    default: return false;
    }
}

// --- PadGrid

std::size_t PadGrid::count() const { return std::clamp<std::size_t>(rows, 1, kMaxSide) * std::clamp<std::size_t>(columns, 1, kMaxSide); }

Rect PadGrid::padRect(std::size_t i) const
{
    const Rect b = body(label);
    const std::size_t across = std::clamp<std::size_t>(columns, 1, kMaxSide), down = std::clamp<std::size_t>(rows, 1, kMaxSide);
    const double w = std::max(0., (b.w - kGap * static_cast<double>(across - 1)) / static_cast<double>(across));
    const double h = std::max(0., (b.h - kGap * static_cast<double>(down - 1)) / static_cast<double>(down));
    const std::size_t row = i / across, column = i % across;
    return {b.x + static_cast<double>(column) * (w + kGap), b.y + static_cast<double>(row) * (h + kGap), w, h};
}

int PadGrid::keyAt(Point p) const
{
    for (std::size_t i = 0; i < count(); ++i)
        if (padRect(i).contains(p)) return static_cast<int>(i);
    return -1;
}

double PadGrid::strength(std::size_t i, Point p) const
{
    const Rect r = padRect(i);
    const double x = (p.x - r.center().x) / std::max(1., r.w / 2), y = (p.y - r.center().y) / std::max(1., r.h / 2);
    return 1 - 0.8 * std::min(1., std::hypot(x, y));
}

void PadGrid::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect b = body(label);
    if (b.w < 16 || b.h < 16) return;
    caption(out, l, m_bounds, label);
    for (std::size_t i = 0; i < count(); ++i) {
        const Rect r = padRect(i);
        const double radius = std::min({kCorner, r.w / 2, r.h / 2}), v = level(i);
        face(out, l, *this, r, radius, v > 0 ? Face::On : Face::Up, hovered && r.contains(pointerAt));
        if (v > 0) out.fillRect(r, radius, l.accent.alpha(0.25 + 0.6 * v));
        const std::string name = i < names.size() && !names[i].empty() ? names[i] : std::to_string(i + 1);
        out.text(r.inset(4), name, std::min(kWords, std::max(8., r.h * 0.4)), v > 0.4 ? l.theme.dark : l.text, Align::Center, Weight::Bold);
        if (focused && i == current()) ring(out, l, r, radius);
    }
}

// --- Piano

std::size_t Piano::count() const { return static_cast<std::size_t>(std::clamp<int>(static_cast<int>(std::min<std::size_t>(keys, 128)), 1, 128)); }

bool Piano::black(int note)
{
    const int n = ((note % 12) + 12) % 12;
    return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
}

Rect Piano::keyRect(std::size_t i) const
{
    const Rect b = body(label);
    int whites = 0, before = 0;
    for (std::size_t k = 0; k < count(); ++k) {
        if (black(first + static_cast<int>(k))) continue;
        ++whites;
        if (k < i) ++before;
    }
    const double w = b.w / std::max(1, whites);
    if (!black(first + static_cast<int>(i))) return {b.x + w * before, b.y, w, b.h};
    const double x = std::clamp(b.x + w * before - w * 0.3, b.x, std::max(b.x, b.right() - w * 0.6)); // between its neighbours
    return {x, b.y, w * 0.6, b.h * 0.62};
}

int Piano::keyAt(Point p) const
{
    if (!body(label).contains(p)) return -1;
    int white = -1;
    for (std::size_t i = 0; i < count(); ++i) {
        if (!keyRect(i).contains(p)) continue;
        if (black(first + static_cast<int>(i))) return static_cast<int>(i); // above the white ones
        white = static_cast<int>(i);
    }
    return white;
}

double Piano::strength(std::size_t i, Point p) const
{
    const Rect r = keyRect(i);
    return 0.2 + 0.8 * (p.y - r.y) / std::max(1., r.h);
}

void Piano::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Theme &t = l.theme;
    const Rect b = body(label);
    if (b.w < 24 || b.h < 24) return;
    caption(out, l, m_bounds, label);
    const Color ivory = enabled ? Color::rgb(0xe9e9ee) : t.muted.mix(t.window, 0.3), ebony = Color::rgb(0x17171c);
    out.pushClip(b, kSmallCorner);
    for (const bool dark : {false, true})
        for (std::size_t i = 0; i < count(); ++i) {
            const int note = first + static_cast<int>(i);
            if (black(note) != dark) continue;
            const Rect r = keyRect(i);
            const double v = level(i), radius = std::min(4., r.w / 3);
            const Color rest = dark ? ebony : ivory;
            const Color down = l.accent.mix(rest, 0.45 * (1 - v));
            const Rect face = dark ? r : Rect{r.x + 0.5, r.y, r.w - 1, r.h};
            out.fillRect(face, radius, v > 0 ? Paint(down) : Paint::linear({r.x, r.y}, {r.x, r.bottom()}, rest.mix(kWhite, dark ? 0.18 : 0), rest));
            out.strokeRect(face.inset(0.5), radius, 1, dark ? t.shadow.alpha(0.8) : ebony.alpha(0.3));
            if (((note % 12) + 12) % 12 == 0 && r.w >= 14) // middle C, note 60, is C4
                out.text({r.x, r.bottom() - 17, r.w, 14}, "C" + std::to_string(note / 12 - 1), 9, ebony.alpha(0.65));
            if (focused && i == current()) out.strokeRect(face.inset(1.5), radius, 2, l.accent);
        }
    out.popClip();
    rim(out, l, *this, b, kSmallCorner);
}

// --- TapTempo

TapTempo::TapTempo()
{
    value.setRange(20, 300);
    value.decimals = 1;
    value.defaultValue = 120;
    value.setValue(120);
}

Rect TapTempo::keyRect() const
{
    const Rect b = body(label);
    return {b.x, b.y, std::max(0., b.w * 0.55 - 4), b.h};
}

Rect TapTempo::textRect() const
{
    const Rect b = body(label), k = keyRect();
    return {k.right() + 8, b.y, std::max(0., b.right() - k.right() - 8), b.h};
}

void TapTempo::tap()
{
    const double now = clock ? clock() : std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (!m_taps.empty() && (now - m_taps.back() > kPause || now <= m_taps.back())) m_taps.clear();
    m_taps.push_back(now);
    if (m_taps.size() > kTaps) m_taps.erase(m_taps.begin());
    m_beat = 0; // the beat falls under the finger
    haptic(Haptic::Tick);
    if (m_taps.size() < 2) return;
    if (value.edit(60 * static_cast<double>(m_taps.size() - 1) / (now - m_taps.front()))) update();
}

bool TapTempo::press(Point p, Modifiers m)
{
    if (isEditing() || !editable() || !keyRect().contains(p)) return false;
    begin(m.pointer);
    tap();
    return true;
}

bool TapTempo::key(Key k, Modifiers m)
{
    if (k == Key::Escape) return cancel();
    if (isEditing() || !editable()) return false;
    if (k == Key::Reset) return resetToDefault();
    const int dir = direction(k);
    if (!dir && k != Key::Activate) return false;
    instant([&] {
        if (dir)
            value.edit(value.value() + dir * m.speed());
        else
            tap();
    });
    return true;
}

bool TapTempo::wheel(Point p, double steps, Modifiers m) { return body(label).contains(p) && wheelKeys(steps, m); }

bool TapTempo::tick(double dt)
{
    if (!enabled || !std::isfinite(dt) || dt <= 0) return false;
    m_beat = wrapped(m_beat + std::min(dt, 0.25) * value.value() / 60);
    return true;
}

void TapTempo::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect k = keyRect(), r = textRect();
    if (k.w < 16 || k.h < 16) return;
    caption(out, l, m_bounds, label);
    const double radius = std::min(kCorner, k.h / 2), light = enabled ? std::max(0., 1 - m_beat * 3) : 0;
    face(out, l, *this, k, radius, isEditing() ? Face::Down : Face::Up, hovered && k.contains(pointerAt));
    if (light > 0 && !isEditing()) out.fillRect(k, radius, l.accent.alpha(0.35 * light));
    out.text(k.inset(4), "TAP", kWords, isEditing() ? l.theme.dark : l.text, Align::Center, Weight::Bold);
    out.value({r.x, r.y, r.w, r.h * 0.68}, value.text(), std::min(24., r.h * 0.5), l.accent);
    out.text({r.x, r.y + r.h * 0.64, r.w, r.h * 0.3}, "BPM", l.theme.caption, l.muted);
    if (focused) ring(out, l, body(label), kCorner);
}

// --- HoldButton

bool HoldButton::press(Point p, Modifiers m)
{
    if (isEditing() || !editable() || !m_bounds.contains(p)) return false;
    stop();
    begin(m.pointer);
    m_waiting = true;
    return true;
}

bool HoldButton::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    if (m_waiting && !m_bounds.contains(p)) stop();
    return true;
}

bool HoldButton::release(Modifiers m)
{
    if (!isEditing() || m.pointer != pointer()) return false;
    stop();
    if (value.edit(0)) update();
    end();
    return true;
}

void HoldButton::stop()
{
    m_waiting = m_keyboard = false;
    m_progress = 0;
}

void HoldButton::restore()
{
    stop();
    value.setValue(0);
}

bool HoldButton::key(Key k, Modifiers)
{
    if (k == Key::Escape) {
        if (!m_keyboard) return cancel();
        stop();
        return true;
    }
    if (k != Key::Activate || isEditing() || !editable()) return false;
    const bool start = !m_keyboard;
    stop();
    m_waiting = m_keyboard = start;
    return true;
}

bool HoldButton::tick(double dt)
{
    if (!m_waiting || !std::isfinite(dt) || dt <= 0) return false;
    if (!editable()) {
        if (!cancel()) stop();
        return true;
    }
    m_progress += seconds > 0 ? std::min(dt, 0.25) / seconds : 1; // a stalled host does not fire it
    if (m_progress < 1) return true;
    const bool keyboard = m_keyboard;
    stop();
    haptic(Haptic::Bump);
    if (keyboard) {
        instant([&] {
            if (value.edit(1)) update();
            if (value.edit(0)) update();
        });
    } else {
        m_progress = 1;
        if (value.edit(1)) update();
    }
    return true;
}

void HoldButton::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect b = m_bounds;
    if (b.w < 16 || b.h < 16) return;
    const double radius = std::min(kCorner, b.h / 2);
    const bool over = hovered && b.contains(pointerAt);
    face(out, l, *this, b, radius, fired() ? Face::Down : Face::Up, over);
    if (m_progress > 0 && !fired()) {
        out.pushClip(b, radius);
        out.fillRect({b.x, b.y, b.w * std::min(1., m_progress), b.h}, 0, l.accent.alpha(0.5));
        out.popClip();
    }
    out.strokeRect(b.inset(3), std::max(0., radius - 3), 1, l.accent.alpha(fired() ? 0 : 0.5)); // a second edge: not a plain button
    out.text(b.inset(6), label, kWords, fired() ? l.theme.dark : l.text, Align::Center, Weight::Bold);
    if (focused) ring(out, l, b, radius);
}

} // namespace pxs::ui
