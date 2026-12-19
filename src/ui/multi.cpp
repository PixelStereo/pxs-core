#include <pxs/ui/multi.h>

#include "look.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace pxs::ui {
namespace {

using TimeKey = core::timeline::Key;

double unit(double v, double lo, double hi) { return hi != lo && std::isfinite(v) ? std::clamp((v - lo) / (hi - lo), 0., 1.) : 0; }
double rounded(double v, double scale) { return std::round(v * scale) / scale; }

// A dot of a control: white, ringed with its colour, glowing
void cap(DrawList &out, Point at, double radius, double ring, Color colour, double halo)
{
    if (halo > 0) out.fillCircle(at, radius * 1.9, Paint::radial(at, radius * 1.9, colour.alpha(0.8 * halo), colour.alpha(0)));
    out.fillCircle(at, radius, Color::rgb(0xf2f2f5));
    out.arc(at, radius - ring / 2, 0, 2 * kPi, ring, colour);
}

// The panel several things are played on, with its grid
void board(DrawList &out, const Look &l, Rect r, int divisions, bool focused)
{
    slab(out, l, r, 12);
    out.pushClip(r, 12);
    for (int i = 1; i < divisions; ++i) {
        const double f = static_cast<double>(i) / divisions;
        const Color line = l.theme.light.alpha(2 * i == divisions ? 0.75 : 0.4);
        out.line({r.x + r.w * f, r.y}, {r.x + r.w * f, r.bottom()}, 1, line);
        out.line({r.x, r.y + r.h * f}, {r.right(), r.y + r.h * f}, 1, line);
    }
    out.popClip();
    out.strokeRect(r.inset(0.5), 12, 1, focused ? l.accent : l.theme.light.alpha(0.8));
}

} // namespace

Color hueColor(std::size_t i)
{
    const double h = static_cast<double>((190 + 62 * i) % 360) / 60, c = (1 - std::abs(2 * 0.6 - 1)) * 0.7;
    const double x = c * (1 - std::abs(std::fmod(h, 2) - 1)), m = 0.6 - c / 2;
    const auto channel = [&](int k) {
        const int sector = (static_cast<int>(h) + k) % 6;
        const double v = sector == 0 || sector == 5 ? c : sector == 1 || sector == 4 ? x : 0;
        return static_cast<std::uint8_t>(std::lround((v + m) * 255));
    };
    return {channel(0), channel(4), channel(2), 255};
}

// --- PointsPad

bool PointsPad::held(std::size_t ball) const
{
    return std::any_of(m_held.begin(), m_held.end(), [&](const auto &h) { return h.second == ball; });
}

Point PointsPad::at(std::size_t i) const
{
    const Rect a = body(label);
    const Ball &b = balls[i];
    return {a.x + unit(b.x, b.minX, b.maxX) * a.w, a.bottom() - unit(b.y, b.minY, b.maxY) * a.h};
}

void PointsPad::set(std::size_t ball, double x, double y)
{
    if (ball >= balls.size() || held(ball) || !std::isfinite(x) || !std::isfinite(y)) return;
    balls[ball].x = x;
    balls[ball].y = y;
}

void PointsPad::put(std::size_t i, Point p)
{
    if (i >= balls.size()) return;
    const Rect a = body(label);
    Ball &b = balls[i];
    const double x = rounded(b.minX + std::clamp((p.x - a.x) / std::max(1., a.w), 0., 1.) * (b.maxX - b.minX), 1e4);
    const double y = rounded(b.minY + std::clamp((a.bottom() - p.y) / std::max(1., a.h), 0., 1.) * (b.maxY - b.minY), 1e4);
    if (x == b.x && y == b.y) return;
    b.x = x;
    b.y = y;
    m_changed = i;
    update();
}

bool PointsPad::press(Point p, Modifiers m)
{
    if (!editable() || !body(label).contains(p) || m_held.count(m.pointer)) return false;
    std::size_t best = balls.size();
    double nearest = 0;
    for (std::size_t i = 0; i < std::min(balls.size(), kMax); ++i) {
        if (held(i)) continue;
        const Point q = at(i);
        const double d = std::hypot(q.x - p.x, q.y - p.y);
        if (best == balls.size() || d < nearest) {
            best = i;
            nearest = d;
        }
    }
    if (best == balls.size()) return false;
    if (m_held.empty()) {
        m_before = balls;
        begin(m.pointer);
    }
    m_held[m.pointer] = best;
    haptic(Haptic::Tick);
    put(best, p);
    return true;
}

bool PointsPad::move(Point p, Modifiers m)
{
    const auto it = m_held.find(m.pointer);
    if (it == m_held.end() || !std::isfinite(p.x) || !std::isfinite(p.y)) return false;
    if (!editable()) return cancel(), false;
    put(it->second, p);
    return true;
}

bool PointsPad::release(Modifiers m)
{
    const auto it = m_held.find(m.pointer);
    if (it == m_held.end()) return false;
    const std::size_t ball = it->second;
    m_held.erase(it);
    if (onBallUp) onBallUp(ball);
    if (m_held.empty()) end();
    return true;
}

bool PointsPad::cancel()
{
    if (m_held.empty()) return false;
    balls = m_before;
    m_held.clear();
    return Control::cancel();
}

void PointsPad::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect a = body(label);
    if (a.w < 32 || a.h < 32) return;
    caption(out, l, m_bounds, label);
    board(out, l, a, 2, focused);
    for (std::size_t i = 0; i < std::min(balls.size(), kMax); ++i) {
        const Point q = at(i);
        const bool hot = held(i);
        const Color colour = enabled ? balls[i].color.value_or(hueColor(i)) : l.muted;
        const double r = hot ? 15 : 13;
        cap(out, q, r, 4, colour, enabled ? (hot ? 0.9 : 0.55) : 0);
        out.text({q.x - r, q.y - 8, 2 * r, 16}, std::to_string(i + 1), 12, Color::rgb(0x14141a), Align::Center, Weight::Bold);
    }
}

// --- MultiSlider

Rect MultiSlider::barRect(std::size_t i) const
{
    const Rect b = body(label);
    const std::size_t n = std::max<std::size_t>(1, std::min(values.size(), kMax));
    const double length = horizontal ? b.h : b.w;
    const double bar = std::max(0., (length - kGap * static_cast<double>(n - 1)) / static_cast<double>(n));
    const double at = static_cast<double>(i) * (bar + kGap);
    return horizontal ? Rect{b.x, b.y + at, b.w, bar} : Rect{b.x + at, b.y, bar, b.h};
}

double MultiSlider::snapped(double fraction) const
{
    const double st = step > 0 ? step : 0.01;
    const double v = min + std::round(fraction * (max - min) / st) * st;
    return std::clamp(rounded(v, 1e9), std::min(min, max), std::max(min, max));
}

void MultiSlider::apply(Point p)
{
    const Rect b = body(label);
    const int n = static_cast<int>(std::min(values.size(), kMax));
    if (n == 0) return;
    const double along = horizontal ? (p.y - b.y) / std::max(1., b.h) : (p.x - b.x) / std::max(1., b.w);
    const int i = std::clamp(static_cast<int>(std::floor(std::clamp(along, -1., 2.) * n)), 0, n - 1);
    const double f = std::clamp(horizontal ? (p.x - b.x) / std::max(1., b.w) : (b.bottom() - p.y) / std::max(1., b.h), 0., 1.);
    const int from = m_last < 0 ? i : std::min(m_last, n - 1);
    bool changed = false;
    // the bars passed over take the values on the way there
    for (int k = std::min(from, i); k <= std::max(from, i); ++k) {
        const double way = from == i ? 1. : static_cast<double>(k - from) / (i - from);
        const double v = snapped(from == i ? f : m_lastFraction + (f - m_lastFraction) * way);
        double &slot = values[static_cast<std::size_t>(k)];
        changed = changed || v != slot;
        slot = v;
    }
    m_last = i;
    m_lastFraction = f;
    m_current = static_cast<std::size_t>(i);
    if (changed) update();
}

bool MultiSlider::press(Point p, Modifiers m)
{
    if (isEditing() || !editable() || values.empty() || !body(label).contains(p)) return false;
    m_before = values;
    m_last = -1;
    begin(m.pointer);
    apply(p);
    return true;
}

bool MultiSlider::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    apply(p);
    return true;
}

bool MultiSlider::key(Key k, Modifiers m)
{
    if (k == Key::Escape) return cancel();
    const std::size_t n = std::min(values.size(), kMax);
    if (isEditing() || !editable() || n == 0) return false;
    m_current = std::min(m_current, n - 1);
    const Key next = horizontal ? Key::Down : Key::Right, previous = horizontal ? Key::Up : Key::Left;
    const Key more = horizontal ? Key::Right : Key::Up, less = horizontal ? Key::Left : Key::Down;
    if (k == next || k == previous) {
        m_current = k == next ? std::min(m_current + 1, n - 1) : m_current - (m_current > 0 ? 1 : 0);
        return true;
    }
    if (k != more && k != less) return false;
    const double st = step > 0 ? step : 0.01;
    const double by = std::max(st, std::abs(max - min) * (m.fine ? 0.002 : 0.02));
    const double v = std::clamp(values[m_current] + (k == more ? by : -by), std::min(min, max), std::max(min, max));
    instant([&] {
        values[m_current] = snapped(unit(v, min, max));
        update();
    });
    return true;
}

void MultiSlider::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect b = body(label);
    if (b.w < 16 || b.h < 16) return;
    caption(out, l, m_bounds, label);
    for (std::size_t i = 0; i < std::min(values.size(), kMax); ++i) {
        const Rect r = barRect(i);
        const double radius = std::min({6., r.w / 2, r.h / 2});
        slab(out, l, r, radius);
        filled(out, l, r, radius, unit(values[i], min, max), !horizontal, enabled ? 0.7 : 0);
        out.strokeRect(r.inset(0.5), radius, 1, focused && i == m_current ? l.accent : l.theme.light.alpha(0.6));
    }
}

// --- AdsrEditor

Rect AdsrEditor::area() const
{
    const Rect b = body(label);
    return {b.x + kPad, b.y + kPad, std::max(1., b.w - 2 * kPad), std::max(1., b.h - 2 * kPad - 20)};
}

std::array<Point, 4> AdsrEditor::handles() const
{
    const Rect a = area();
    const auto x = [&](double f) { return a.x + a.w * f; };
    const auto y = [&](double level) { return a.bottom() - a.h * std::clamp(level, 0., 1.); };
    const auto part = [&](double s) { return kSlot * std::clamp(s / top(), 0., 1.); };
    const double s = values[2];
    return {{{x(part(values[0])), y(1)}, {x(kSlot + part(values[1])), y(s)}, {x(kHold), y(s)}, {x(kHold + part(values[3])), y(0)}}};
}

void AdsrEditor::apply(Point p)
{
    const Rect a = area();
    const double fx = (p.x - a.x) / a.w;
    const auto time = [&](double f) { return std::clamp(f, 0., 1.) * top(); };
    std::array<double, 4> v = values;
    if (m_grab == 0) v[0] = time(fx / kSlot);
    if (m_grab == 1) v[1] = time((fx - kSlot) / kSlot);
    if (m_grab == 2) v[2] = std::clamp((a.bottom() - p.y) / a.h, 0., 1.);
    if (m_grab == 3) v[3] = time((fx - kHold) / kSlot);
    for (double &n : v) n = rounded(n, 1000);
    if (v == values) return;
    values = v;
    update();
}

bool AdsrEditor::press(Point p, Modifiers m)
{
    if (isEditing() || !editable() || !body(label).contains(p)) return false;
    const std::array<Point, 4> h = handles();
    int grab = -1;
    double best = kReach;
    for (int i = 0; i < 4; ++i) {
        const double d = std::hypot(h[static_cast<std::size_t>(i)].x - p.x, h[static_cast<std::size_t>(i)].y - p.y);
        if (d <= best) {
            best = d;
            grab = i;
        }
    }
    if (grab < 0) return false;
    m_grab = m_current = grab;
    m_before = values;
    begin(m.pointer);
    haptic(Haptic::Tick);
    apply(p);
    return true;
}

bool AdsrEditor::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    apply(p);
    return true;
}

bool AdsrEditor::key(Key k, Modifiers m)
{
    if (k == Key::Escape) return cancel();
    if (isEditing() || !editable()) return false;
    if (k == Key::Left || k == Key::Right) {
        m_current = std::clamp(m_current + (k == Key::Right ? 1 : -1), 0, 3);
        return true;
    }
    if (k != Key::Up && k != Key::Down) return false;
    const double range = m_current == 2 ? 1 : top();
    double &v = values[static_cast<std::size_t>(m_current)];
    const double to = rounded(std::clamp(v + (k == Key::Up ? 1 : -1) * range * (m.fine ? 0.002 : 0.02), 0., range), 1000);
    instant([&] {
        v = to;
        update();
    });
    return true;
}

void AdsrEditor::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect b = body(label);
    if (b.w < 80 || b.h < 72) return;
    caption(out, l, m_bounds, label);
    board(out, l, b, 1, focused);
    const Rect a = area();
    const std::array<Point, 4> h = handles();
    std::vector<Point> line{{a.x, a.bottom()}, h[0], h[1], h[2], h[3]};
    std::vector<Point> under = line;
    under.push_back({h[3].x, a.bottom()});
    out.pushClip(b, 12);
    out.polygon(std::move(under), Paint::linear({a.x, a.y}, {a.x, a.bottom()}, l.accent.alpha(0.28), l.accent.alpha(0.05)));
    out.polyline(line, 9, l.accent.alpha(0.12));
    out.polyline(line, 6, l.accent.alpha(0.22));
    out.polyline(std::move(line), 3, l.accent);
    out.popClip();
    for (int i = 0; i < 4; ++i)
        cap(out, h[static_cast<std::size_t>(i)], 9, 3, l.accent,
            !editable() ? 0 : (isEditing() && m_grab == i) || (focused && m_current == i) ? 0.9 : 0.4);
    char words[96];
    std::snprintf(words, sizeof words, "A %.2f s   D %.2f s   S %.2f   R %.2f s", values[0], values[1], values[2], values[3]);
    std::string said = words;
    std::replace(said.begin(), said.end(), ',', '.'); // whatever the locale
    out.value({b.x + 4, b.bottom() - 20, b.w - 8, 16}, std::move(said), 12, l.muted);
}

// --- CurveEditor

Point CurveEditor::at(std::size_t i) const
{
    const Rect b = body(label);
    return {b.x + std::clamp(keys[i].t, 0., 1.) * b.w, b.bottom() - std::clamp(keys[i].v, 0., 1.) * b.h};
}

int CurveEditor::nearest(Point p) const
{
    int best = -1;
    double d = kReach;
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const Point q = at(i);
        const double e = std::hypot(q.x - p.x, q.y - p.y);
        if (e < d) {
            d = e;
            best = static_cast<int>(i);
        }
    }
    return best;
}

// Keys stay in order: an inner one between its neighbours, the two ends at their time
void CurveEditor::place(int k, double t, double v)
{
    if (k < 0 || k >= static_cast<int>(keys.size())) return;
    const auto i = static_cast<std::size_t>(k);
    TimeKey next = keys[i];
    next.v = rounded(std::clamp(v, 0., 1.), 1000);
    if (i > 0 && i + 1 < keys.size()) {
        const double lo = keys[i - 1].t + 0.01, hi = keys[i + 1].t - 0.01;
        if (lo <= hi) next.t = rounded(std::clamp(t, lo, hi), 1000);
    }
    if (next.t == keys[i].t && next.v == keys[i].v) return;
    keys[i] = next;
    update();
}

bool CurveEditor::press(Point p, Modifiers m)
{
    const Rect b = body(label);
    if (isEditing() || !editable() || !b.contains(p)) return false;
    m_before = keys;
    int hit = nearest(p);
    begin(m.pointer);
    if (hit < 0) { // an empty place: a key is added
        TimeKey k;
        k.t = rounded(std::clamp((p.x - b.x) / std::max(1., b.w), 0.01, 0.99), 1000);
        k.v = rounded(std::clamp((b.bottom() - p.y) / std::max(1., b.h), 0., 1.), 1000);
        const auto where = std::find_if(keys.begin(), keys.end(), [&](const TimeKey &o) { return o.t > k.t; });
        hit = static_cast<int>(where - keys.begin());
        keys.insert(where, k);
        update();
    }
    m_selected = hit;
    return true;
}

bool CurveEditor::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    const Rect b = body(label);
    place(m_selected, (p.x - b.x) / std::max(1., b.w), (b.bottom() - p.y) / std::max(1., b.h));
    return true;
}

bool CurveEditor::doubleClick(Point p, Modifiers)
{
    if (isEditing() || !editable() || !body(label).contains(p)) return false;
    const int hit = nearest(p);
    if (hit <= 0 || hit + 1 >= static_cast<int>(keys.size())) return false;
    instant([&] {
        keys.erase(keys.begin() + hit);
        m_selected = -1;
        update();
    });
    return true;
}

bool CurveEditor::setCurve(int curve)
{
    if (isEditing() || !editable() || m_selected < 0 || m_selected + 1 >= static_cast<int>(keys.size())) return false;
    instant([&] {
        keys[static_cast<std::size_t>(m_selected)].curve = curve;
        update();
    });
    return true;
}

bool CurveEditor::key(Key k, Modifiers m)
{
    if (k == Key::Escape) return cancel();
    if (isEditing() || !editable() || keys.empty()) return false;
    const int last = static_cast<int>(keys.size()) - 1;
    if (k == Key::Activate) { // the next key
        m_selected = m_selected >= last ? 0 : m_selected + 1;
        return true;
    }
    if (m_selected < 0 || m_selected > last) return false;
    const TimeKey &now = keys[static_cast<std::size_t>(m_selected)];
    const double by = m.fine ? 0.002 : 0.02;
    double t = now.t, v = now.v;
    if (k == Key::Left || k == Key::Right)
        t += k == Key::Right ? by : -by;
    else if (k == Key::Up || k == Key::Down)
        v += k == Key::Up ? by : -by;
    else
        return false;
    instant([&] { place(m_selected, t, v); });
    return true;
}

void CurveEditor::restore()
{
    keys = m_before;
    m_selected = std::min(m_selected, static_cast<int>(keys.size()) - 1);
}

void CurveEditor::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect b = body(label);
    if (b.w < 32 || b.h < 32) return;
    caption(out, l, m_bounds, label);
    board(out, l, b, 4, focused);
    if (!keys.empty()) {
        constexpr int kSegments = 120;
        std::vector<Point> line;
        line.reserve(kSegments + 1);
        for (int i = 0; i <= kSegments; ++i) {
            const double t = static_cast<double>(i) / kSegments;
            const double v = core::timeline::curveAt(keys, t);
            line.push_back({b.x + t * b.w, b.bottom() - std::clamp(std::isfinite(v) ? v : t, 0., 1.) * b.h});
        }
        out.polyline(line, 7, l.accent.alpha(0.16));
        out.polyline(std::move(line), 2.5, l.accent);
    }
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const bool picked = static_cast<int>(i) == m_selected;
        cap(out, at(i), picked ? 9 : 7, 3, l.accent, !editable() ? 0 : picked ? 0.8 : 0.3);
    }
}

} // namespace pxs::ui
