#include <pxs/ui/color.h>

#include "look.h"

#include <algorithm>
#include <cmath>

namespace pxs::ui {
namespace {

double unit(double v) { return std::isfinite(v) ? std::clamp(v, 0., 1.) : 0; }

} // namespace

Rgb toRgb(Hsv c)
{
    const double h = unit(c.h) * 6, s = unit(c.s), v = unit(c.v);
    // each channel is full over a third of the turn, and fades over a sixth on each side
    const auto channel = [&](double offset) {
        const double k = std::fmod(offset + h, 6.);
        return v - v * s * std::clamp(std::min(k, 4 - k), 0., 1.);
    };
    return {channel(5), channel(3), channel(1)};
}

Hsv toHsv(Rgb c)
{
    const double r = unit(c.r), g = unit(c.g), b = unit(c.b);
    const double high = std::max({r, g, b}), low = std::min({r, g, b}), d = high - low;
    double h = 0;
    if (d > 0) {
        if (high == r)
            h = std::fmod((g - b) / d + 6, 6.);
        else if (high == g)
            h = (b - r) / d + 2;
        else
            h = (r - g) / d + 4;
    }
    return {h / 6, high > 0 ? d / high : 0, high};
}

Color toColor(Rgb c)
{
    const auto byte = [](double v) { return static_cast<std::uint8_t>(std::lround(unit(v) * 255)); };
    return {byte(c.r), byte(c.g), byte(c.b), 255};
}

std::string toHex(Rgb c)
{
    const Color q = toColor(c);
    std::string out = "#";
    for (const std::uint8_t byte : {q.r, q.g, q.b}) {
        out += "0123456789ABCDEF"[byte / 16];
        out += "0123456789ABCDEF"[byte % 16];
    }
    return out;
}

// --- ColorSwatch

bool ColorSwatch::choose(Rgb c)
{
    if (!editable()) return false;
    instant([&] {
        value = c;
        update();
    });
    return true;
}

bool ColorSwatch::key(Key k, Modifiers)
{
    if (!editable() || k != Key::Activate) return false;
    if (onRequest) onRequest(Request::ColorSheet);
    return true;
}

void ColorSwatch::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect b = body(label);
    if (b.w < 16 || b.h < 16) return;
    caption(out, l, m_bounds, label);
    const double radius = std::min(kCorner, b.h / 2);
    const Color c = enabled ? toColor(value) : toColor(value).mix(theme.window, 0.65);
    if (enabled)
        for (int i = 6; i >= 1; --i) out.fillRect(b.inset(-i * 1.5), radius + i * 1.5, c.alpha(0.06));
    out.fillRect(b, radius, c);
    rim(out, l, *this, b, radius);
}

// --- ColorPicker

void ColorPicker::setValue(Rgb c)
{
    Hsv next = toHsv(c);
    if (next.v <= 0) next.s = m_hsv.s; // black has no saturation of its own
    if (next.s <= 0 || next.v <= 0) next.h = m_hsv.h; // nor a grey a hue
    m_hsv = next;
}

Rect ColorPicker::hueRect() const
{
    const Rect b = body(label);
    const double h = std::min(34., b.h);
    return {b.x, b.bottom() - h, b.w, h};
}

Rect ColorPicker::squareRect() const
{
    const Rect b = body(label);
    return {b.x, b.y, b.w, std::max(0., b.h - hueRect().h - 12)};
}

void ColorPicker::apply(Point p)
{
    Hsv next = m_hsv;
    if (m_onHue) {
        const Rect r = hueRect();
        next.h = std::min(0.9999, unit((p.x - r.x) / std::max(1., r.w)));
    } else {
        const Rect r = squareRect();
        next.s = unit((p.x - r.x) / std::max(1., r.w));
        next.v = unit((r.bottom() - p.y) / std::max(1., r.h));
    }
    if (next.h == m_hsv.h && next.s == m_hsv.s && next.v == m_hsv.v) return;
    m_hsv = next;
    update();
}

bool ColorPicker::wheel(Point p, double steps, Modifiers m)
{
    m.alt = true;
    return hueRect().contains(p) && wheelKeys(steps, m);
}

bool ColorPicker::press(Point p, Modifiers m)
{
    if (isEditing() || !editable()) return false;
    const bool hue = hueRect().inset(-5).contains(p);
    if (!hue && !squareRect().contains(p)) return false;
    m_onHue = hue;
    m_before = m_hsv;
    begin(m.pointer);
    apply(p);
    return true;
}

bool ColorPicker::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    apply(p);
    return true;
}

bool ColorPicker::key(Key k, Modifiers m)
{
    if (k == Key::Escape) return cancel();
    if (isEditing() || !editable()) return false;
    const double across = k == Key::Right ? 1 : k == Key::Left ? -1 : 0;
    const double up = k == Key::Up ? 1 : k == Key::Down ? -1 : 0;
    if (across == 0 && up == 0) return false;
    const double by = 0.02 * m.speed();
    instant([&] {
        if (m.alt) { // the hue, round and round
            m_hsv.h = std::fmod(m_hsv.h + (across + up) * by + 1, 1.);
        } else {
            m_hsv.s = unit(m_hsv.s + across * by);
            m_hsv.v = unit(m_hsv.v + up * by);
        }
        update();
    });
    return true;
}

void ColorPicker::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect square = squareRect(), bar = hueRect();
    if (square.w < 32 || square.h < 24) return;
    caption(out, l, m_bounds, label);
    out.value({m_bounds.right() - 90, m_bounds.y, 88, 16}, toHex(value()), theme.caption, l.muted, Align::Right);
    const Color black = Color::rgb(0x000000);
    out.fillRect(square, kCorner, Paint::linear({square.x, square.y}, {square.right(), square.y}, kWhite, toColor(toRgb({m_hsv.h, 1, 1}))));
    out.fillRect(square, kCorner, Paint::linear({square.x, square.y}, {square.x, square.bottom()}, black.alpha(0), black));
    const Rect track{bar.x, bar.center().y - 9, bar.w, 18};
    Paint rainbow = Paint::linear({track.x, track.y}, {track.right(), track.y}, toColor(toRgb({0, 1, 1})), toColor(toRgb({1, 1, 1})));
    for (int i = 1; i < 6; ++i) rainbow.stops.emplace_back(i / 6., toColor(toRgb({i / 6., 1, 1})));
    out.fillRect(track, 9, rainbow);
    if (!enabled) {
        out.fillRect(square, kCorner, theme.window.alpha(0.65));
        out.fillRect(track, 9, theme.window.alpha(0.65));
    }
    const Point at{square.x + m_hsv.s * square.w, square.bottom() - m_hsv.v * square.h};
    const bool taken = isEditing();
    cap(out, l, *this, at, taken && !m_onHue ? kHotCap : kCap, toColor(value()), taken && !m_onHue);
    cap(out, l, *this, {track.x + m_hsv.h * track.w, track.center().y}, taken && m_onHue ? kHotCap : kCap, toColor(toRgb({m_hsv.h, 1, 1})),
        taken && m_onHue);
    if (focused) ring(out, l, square, kCorner);
}

// --- GradientEditor

void GradientEditor::setStops(std::vector<Stop> stops)
{
    if (stops.size() < 2 || stops.size() > kMax) return;
    for (Stop &s : stops) {
        if (!std::isfinite(s.at) || !std::isfinite(s.color.r) || !std::isfinite(s.color.g) || !std::isfinite(s.color.b)) return;
        s.at = std::clamp(s.at, 0., 1.);
    }
    cancel();
    std::stable_sort(stops.begin(), stops.end(), [](const Stop &a, const Stop &b) { return a.at < b.at; });
    m_stops = std::move(stops);
    m_selected = std::clamp(m_selected, 0, static_cast<int>(m_stops.size()) - 1);
}

Rgb GradientEditor::colorAt(double at) const
{
    if (at <= m_stops.front().at) return m_stops.front().color;
    for (std::size_t i = 1; i < m_stops.size(); ++i) {
        const Stop &a = m_stops[i - 1], &b = m_stops[i];
        if (at > b.at) continue;
        const double t = b.at > a.at ? (at - a.at) / (b.at - a.at) : 1;
        return {a.color.r + (b.color.r - a.color.r) * t, a.color.g + (b.color.g - a.color.g) * t, a.color.b + (b.color.b - a.color.b) * t};
    }
    return m_stops.back().color;
}

Rect GradientEditor::stripRect() const
{
    const Rect b = body(label);
    return {b.x, b.y, b.w, std::max(0., b.h - 26)};
}

Point GradientEditor::handle(std::size_t i) const
{
    const Rect r = stripRect();
    return {r.x + kInset + m_stops[i].at * std::max(0., r.w - 2 * kInset), r.bottom() + 14};
}

double GradientEditor::travelAt(Point p) const
{
    const Rect r = stripRect();
    return std::clamp((p.x - r.x - kInset) / std::max(1., r.w - 2 * kInset), 0., 1.);
}

int GradientEditor::handleUnder(Point p) const
{
    int best = -1;
    double nearest = kReach;
    for (std::size_t i = 0; i < m_stops.size(); ++i) {
        const double d = std::abs(handle(i).x - p.x);
        if (d > nearest || (d == nearest && static_cast<int>(i) != m_selected)) continue;
        nearest = d;
        best = static_cast<int>(i);
    }
    return best;
}

void GradientEditor::insert(Stop s)
{
    const auto it = std::upper_bound(m_stops.begin(), m_stops.end(), s, [](const Stop &a, const Stop &b) { return a.at < b.at; });
    const auto added = m_stops.insert(it, s); // before begin(): it may move them all
    m_selected = static_cast<int>(added - m_stops.begin());
}

void GradientEditor::restore()
{
    m_stops = m_before;
    m_selected = m_beforeSelected;
    m_away = false;
}

bool GradientEditor::press(Point p, Modifiers m)
{
    if (isEditing() || !editable() || !body(label).contains(p)) return false;
    const int under = handleUnder(p);
    if (under < 0 && m_stops.size() >= kMax) return false;
    m_before = m_stops;
    m_beforeSelected = m_selected;
    m_away = false;
    begin(m.pointer);
    haptic(Haptic::Tick);
    if (under >= 0) {
        m_selected = under;
        m_hand = m_stops[static_cast<std::size_t>(under)];
        return true;
    }
    m_hand = {travelAt(p), colorAt(travelAt(p))};
    insert(m_hand);
    update();
    return true;
}

bool GradientEditor::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    const Rect b = body(label);
    const bool away = (p.y < b.y - kAway || p.y > b.bottom() + kAway) && (m_away || m_stops.size() > 2);
    const Stop next{travelAt(p), m_hand.color};
    if (away == m_away && (away || next == m_hand)) return true;
    if (!m_away) m_stops.erase(m_stops.begin() + m_selected);
    if (away != m_away) haptic(Haptic::Bump);
    m_away = away;
    m_hand = next;
    if (away)
        m_selected = std::clamp(m_selected, 0, static_cast<int>(m_stops.size()) - 1);
    else
        insert(m_hand);
    update();
    return true;
}

bool GradientEditor::release(Modifiers m)
{
    if (!isEditing() || m.pointer != pointer()) return false;
    m_away = false;
    end();
    return true;
}

bool GradientEditor::doubleClick(Point p, Modifiers)
{
    const int under = handleUnder(p);
    if (isEditing() || !editable() || !body(label).contains(p) || under < 0) return false;
    m_selected = under;
    if (onRequest) onRequest(Request::ColorSheet);
    return true;
}

bool GradientEditor::choose(Rgb c)
{
    Stop &s = m_stops[static_cast<std::size_t>(m_selected)];
    if (isEditing() || !editable() || s.color == c) return false;
    instant([&] {
        s.color = c;
        update();
    });
    return true;
}

bool GradientEditor::key(Key k, Modifiers m)
{
    if (k == Key::Escape) return cancel();
    if (isEditing() || !editable()) return false;
    const int last = static_cast<int>(m_stops.size()) - 1;
    if (k == Key::Up || k == Key::Down) {
        m_selected = std::clamp(m_selected + (k == Key::Up ? 1 : -1), 0, last);
        return true;
    }
    if (k == Key::Activate) {
        if (onRequest) onRequest(Request::ColorSheet);
        return true;
    }
    if (k != Key::Left && k != Key::Right) return false;
    instant([&] {
        Stop s = m_stops[static_cast<std::size_t>(m_selected)];
        const double at = std::clamp(s.at + (k == Key::Right ? 0.01 : -0.01) * m.speed(), 0., 1.);
        if (at == s.at) return;
        m_stops.erase(m_stops.begin() + m_selected);
        s.at = at;
        insert(s);
        update();
    });
    return true;
}

void GradientEditor::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect r = stripRect();
    if (r.w < 2 * kInset + 8 || r.h < 8) return;
    caption(out, l, m_bounds, label);
    Paint line = Paint::linear({r.x + kInset, r.y}, {r.right() - kInset, r.y}, toColor(m_stops.front().color), toColor(m_stops.back().color));
    for (const Stop &s : m_stops) line.stops.emplace_back(s.at, toColor(s.color));
    const double radius = std::min(kCorner, r.h / 2);
    out.fillRect(r, radius, line);
    rim(out, l, *this, r, radius);
    for (std::size_t i = 0; i < m_stops.size(); ++i) {
        const Point h = handle(i);
        const bool chosen = static_cast<int>(i) == m_selected && !m_away;
        out.line({h.x, r.bottom() - 6}, {h.x, h.y}, 2, chosen ? l.accent : l.text.alpha(0.7));
        if (chosen) out.fillCircle(h, 14, l.accent.alpha(0.3));
        out.fillCircle(h, 9, chosen ? l.accent : l.text);
        out.fillCircle(h, 7, toColor(m_stops[i].color));
    }
}

} // namespace pxs::ui
