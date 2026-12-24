// How each control looks. Depth comes from the theme's own surfaces: a soft shadow under what can be taken, a recess where
// it travels, and the accent with a halo for what it holds.
#include "look.h"

#include <algorithm>
#include <cmath>

namespace pxs::ui {

void RangeKnob::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Theme &t = l.theme;
    const Rect d = dialRect();
    const Point c = d.center();
    const double R = d.w / 2;
    if (R < 8) return;

    caption(out, l, m_bounds, label);

    const double ring = std::max(3., d.w / 18);
    const double track = R - ring * 1.7; // inside it, room for the spread ring
    const double n = value.toTravel(value.value());
    const auto angle = [](double at) { return kDialStart + kDialSweep * at; };

    // The recess the arc runs in
    out.arc(c, track, kDialStart, kDialSweep, ring + 2, t.shadow.alpha(0.55));
    out.arc(c, track, kDialStart, kDialSweep, ring, t.dark.mix(t.light, 0.25));

    // The value, from 0 for a range that goes below it
    const double zero = value.range.min < 0 ? value.toTravel(0.) : 0.;
    glowArc(out, c, track, angle(std::min(zero, n)), kDialSweep * std::abs(n - zero), ring, l.accent, l.halo);
    if (value.range.min < 0) {
        const double a = angle(zero);
        out.line({c.x + std::cos(a) * (track - ring), c.y + std::sin(a) * (track - ring)},
                 {c.x + std::cos(a) * (track + ring), c.y + std::sin(a) * (track + ring)}, 1.5, l.muted);
    }

    // The spread: a second accent outside, centred on the value
    if (hasSpread && m_spread > 0) {
        const double lo = std::max(0., n - m_spread), hi = std::min(1., n + m_spread);
        glowArc(out, c, R - ring * 0.35, angle(lo), kDialSweep * (hi - lo), ring * 0.55, l.second, l.halo);
    }

    // The cap
    const double cap = std::max(2., track - ring * 1.4);
    circleShadow(out, c, cap, t.shadow, 1);
    out.fillCircle(c, cap, Paint::linear({c.x, c.y - cap}, {c.x, c.y + cap}, t.light.mix(kWhite, 0.04), t.dark.mix(t.button, 0.55)));
    out.fillCircle(c, cap - 1.5,
                   Paint::radial({c.x, c.y - cap * 0.55}, cap * 1.7, t.button.mix(t.light, hovered || isEditing() ? 0.75 : 0.4),
                                 t.base.mix(t.button, 0.4)));
    out.arc(c, cap - 0.75, kPi * 1.12, kPi * 0.76, 1, kWhite.alpha(0.20));

    // The pointer
    const double a = angle(n);
    const Point from{c.x + std::cos(a) * cap * 0.42, c.y + std::sin(a) * cap * 0.42};
    const Point to{c.x + std::cos(a) * cap * 0.80, c.y + std::sin(a) * cap * 0.80};
    const double pointer = std::max(2.5, d.w / 26);
    if (!valueInside) out.line(from, to, pointer * 2.2, l.accent.alpha(0.22 * l.halo));
    if (valueInside) // short, at the rim: the middle is the value's
        out.line({c.x + std::cos(a) * cap * 0.68, c.y + std::sin(a) * cap * 0.68}, to, pointer, readOnly ? l.muted : l.text);
    else
        out.line(from, to, pointer, readOnly ? l.muted : l.text);

    if (focused) out.arc(c, R + 3, 0, 2 * kPi, 1.5, l.accent.alpha(0.9));

    // The value, in a small well
    const Rect r = readoutRect();
    if (!valueInside) well(out, r, r.h / 2, l, isEditing() && !m_dragSpread);
    out.value(r, value.text(), t.body - 1, l.text);
    if (hasSpread) {
        const Rect s{r.x, r.bottom() + 2, r.w, 16};
        if (isEditing() && m_dragSpread) well(out, s, s.h / 2, l, true);
        out.text(s, "\xC2\xB1 " + std::to_string(std::lround(m_spread * 100)) + " %", t.caption, l.second);
    }
}

void Slider::paintBar(const Look &l, DrawList &out) const
{
    constexpr double corner = 3;
    const Rect b = m_bounds;
    if (b.w < 2 * corner || b.h < 2 * corner) return;
    const Theme &t = l.theme;
    const auto xOf = [&](double v) { return b.x + value.toTravel(v) * b.w; };
    const double xv = xOf(value.value());
    if (gradient.empty()) {
        const double x0 = xOf(origin);
        out.fillRect(b, corner, t.dark);
        out.pushClip(b, corner);
        out.fillRect({std::min(x0, xv), b.y, std::abs(xv - x0), b.h}, 0, l.accent.alpha(0.82));
        out.popClip();
    } else {
        const double strength = enabled ? 1 : 0.4;
        Paint scale = Paint::linear({b.x, b.y}, {b.right(), b.y}, gradient.front().second.alpha(strength), gradient.back().second.alpha(strength));
        for (const auto &[at, colour] : gradient) scale.stops.emplace_back(at, colour.alpha(strength));
        out.fillRect(b, corner, std::move(scale));
    }
    for (int i = 1; i < ticks; ++i) {
        const double x = b.x + b.w * i / ticks;
        out.line({x, b.y + 3}, {x, b.bottom() - 3}, 1, kWhite.alpha(0.15));
    }
    if (!gradient.empty()) {
        out.line({xv, b.y + 2}, {xv, b.bottom() - 2}, 3, t.shadow);
        out.line({xv, b.y + 2}, {xv, b.bottom() - 2}, 1.4, t.text);
    }
    out.strokeRect(b.inset(0.5), corner, 1, focused ? l.accent.alpha(0.55) : t.shadow.alpha(0.35));
}

void Slider::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Theme &t = l.theme;
    const Rect tr = trackRect();
    if (style == Style::Bar) return paintBar(l, out);
    const double r = tr.h / 2;
    if (tr.w < tr.h) return;

    caption(out, l, {m_bounds.x, m_bounds.y, m_bounds.w, 16}, label);

    const auto xOf = [&](double v) { return tr.x + r + value.toTravel(v) * (tr.w - tr.h); };
    const double y = tr.center().y, x0 = xOf(origin), xv = xOf(value.value());
    const bool fromStart = value.toTravel(origin) <= 0;
    groove(out, l, {tr.x + r, y}, {tr.right() - r, y}, {fromStart ? tr.x + r : x0, y}, {xv, y});
    for (int i = 1; i < ticks; ++i) {
        const double x = tr.x + r + (tr.w - tr.h) * i / ticks;
        out.line({x, y - 2}, {x, y + 2}, 1, t.text.alpha(0.3));
    }
    if (!fromStart) out.line({x0, y - 6}, {x0, y + 6}, 1.5, l.muted);

    cap(out, l, *this, {xv, y}, isEditing() ? kHotCap : kCap, l.accent, isEditing());
    if (focused) ring(out, l, tr, r);

    const Rect box = readoutRect();
    well(out, box, kSmallCorner, l, isEditing());
    out.value({box.x + 4, box.y, box.w - 12, box.h}, value.text(), t.body - 1, l.text, Align::Right);
}

void XYPad::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Theme &t = l.theme;
    const Rect a = areaRect();
    if (a.w < 32 || a.h < 32) return;

    if (!label.empty()) { // else that row is the pad's
        out.text({m_bounds.x + 2, m_bounds.y, m_bounds.w * 0.45, 16}, label, t.caption, l.muted, Align::Left, Weight::Bold);
        out.value({m_bounds.x + m_bounds.w * 0.45, m_bounds.y, m_bounds.w * 0.55 - 2, 16}, x.text() + "   " + y.text(), t.caption, l.text,
                  Align::Right);
    }

    const double corner = round ? a.w / 2 : kCorner;
    if (round) {
        slab(out, l, a, corner);
        for (const double f : {0.33, 0.66}) out.arc(a.center(), corner * f, 0, 2 * kPi, 1, t.light.alpha(0.5));
        rim(out, l, *this, a, corner);
    } else {
        board(out, l, *this, a, 4);
    }
    const Rect in = a.inset(inset);
    const Point at{in.x + x.toTravel(x.value()) * in.w, in.bottom() - y.toTravel(y.value()) * in.h};

    // A pool of light around the point, and the two axes through it
    const double reach = std::min(in.w, in.h) * 0.6;
    out.fillRect(a, corner, Paint::radial(at, reach, l.accent.alpha(0.24 * l.halo), l.accent.alpha(0)));
    if (round) {
        out.line(a.center(), at, 3, l.accent.alpha(0.45));
    } else {
        out.line({at.x, a.y + 3}, {at.x, a.bottom() - 3}, 1, l.accent.alpha(0.45));
        out.line({a.x + 3, at.y}, {a.right() - 3, at.y}, 1, l.accent.alpha(0.45));
    }
    cap(out, l, *this, at, isEditing() ? kHotCap : kCap, l.accent, isEditing());
}

} // namespace pxs::ui
