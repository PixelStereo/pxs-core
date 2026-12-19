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

bool ColorSwatch::press(Point p, Modifiers)
{
    if (!editable() || !body(label).contains(p)) return false;
    if (onRequest) onRequest(Request::ColorSheet);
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
    const double radius = std::min(12., b.h / 2);
    const Color c = enabled ? toColor(value) : toColor(value).mix(theme.window, 0.65);
    if (enabled)
        for (int i = 6; i >= 1; --i) out.fillRect(b.inset(-i * 1.5), radius + i * 1.5, c.alpha(0.06));
    out.fillRect(b, radius, c);
    out.strokeRect(b.inset(0.5), radius, 1, focused ? l.accent : theme.light);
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

bool ColorPicker::press(Point p, Modifiers m)
{
    if (isEditing() || !editable()) return false;
    const bool hue = hueRect().contains(p);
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
    const double by = m.fine ? 0.002 : 0.02;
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
    out.fillRect(square, 12, Paint::linear({square.x, square.y}, {square.right(), square.y}, kWhite, toColor(toRgb({m_hsv.h, 1, 1}))));
    out.fillRect(square, 12, Paint::linear({square.x, square.y}, {square.x, square.bottom()}, black.alpha(0), black));
    const Rect track{bar.x, bar.center().y - 9, bar.w, 18};
    Paint rainbow = Paint::linear({track.x, track.y}, {track.right(), track.y}, toColor(toRgb({0, 1, 1})), toColor(toRgb({1, 1, 1})));
    for (int i = 1; i < 6; ++i) rainbow.stops.emplace_back(i / 6., toColor(toRgb({i / 6., 1, 1})));
    out.fillRect(track, 9, rainbow);
    if (!enabled) {
        out.fillRect(square, 12, theme.window.alpha(0.65));
        out.fillRect(track, 9, theme.window.alpha(0.65));
    }
    const auto ring = [&](Point at, double r, Color fill) {
        circleShadow(out, at, r, theme.shadow, 1);
        out.fillCircle(at, r, kWhite);
        out.fillCircle(at, r - 3, fill);
    };
    ring({square.x + m_hsv.s * square.w, square.bottom() - m_hsv.v * square.h}, 11, toColor(value()));
    ring({track.x + m_hsv.h * track.w, track.center().y}, 14, toColor(toRgb({m_hsv.h, 1, 1})));
    if (focused) out.strokeRect(square.inset(-2), 14, 1.5, l.accent);
}

} // namespace pxs::ui
