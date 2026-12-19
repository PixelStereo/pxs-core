// How each control looks. Depth comes from the theme's own surfaces: a soft shadow under what can be taken, a recess where
// it travels, and the accent with a halo for what it holds.
#include <pxs/ui/controls.h>

#include <algorithm>
#include <cmath>

namespace pxs::ui {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDialStart = 0.75 * kPi, kDialSweep = 1.5 * kPi; // from lower left, clockwise, to lower right
constexpr Color kWhite = Color::rgb(0xffffff);

// The colours of one control in its state
struct Look {
    Theme theme;
    Color accent, second, text, muted;
    double halo; // strength of the glow: more under the hand, none when disabled
};

Look look(const Theme &t, const Control &c)
{
    Look l{t, t.accent, t.secondaryAccent, t.text, t.muted, c.isEditing() ? 1. : c.hovered ? 0.7 : 0.4};
    if (!c.enabled) {
        l.accent = t.muted.mix(t.window, 0.55);
        l.second = l.accent;
        l.text = l.muted = t.muted.mix(t.window, 0.45);
        l.halo = 0;
    } else if (c.readOnly) {
        l.accent = t.accent.mix(t.muted, 0.45);
        l.second = t.secondaryAccent.mix(t.muted, 0.45);
        l.halo = 0;
    }
    return l;
}

// A circular soft shadow, falling below
void circleShadow(DrawList &out, Point c, double r, Color colour, double strength)
{
    const Point at{c.x, c.y + r * 0.14};
    for (int i = 5; i >= 1; --i)
        out.fillCircle(at, r + i * r * 0.035, colour.alpha(strength * 0.11));
}

void rectShadow(DrawList &out, Rect r, double radius, Color colour, double strength)
{
    for (int i = 4; i >= 1; --i) {
        Rect s = r.inset(-i);
        s.y += 2;
        out.fillRect(s, radius + i, colour.alpha(strength * 0.1));
    }
}

// An arc of light: two wide faint passes, then the line itself
void glowArc(DrawList &out, Point c, double r, double start, double sweep, double width, Color colour, double halo)
{
    if (halo > 0) {
        out.arc(c, r, start, sweep, width * 2.6, colour.alpha(0.10 * halo));
        out.arc(c, r, start, sweep, width * 1.7, colour.alpha(0.20 * halo));
    }
    out.arc(c, r, start, sweep, width,
            Paint::linear({c.x - r, c.y + r}, {c.x + r, c.y - r}, colour.mix(Color::rgb(0x000000), 0.14), colour.mix(kWhite, 0.18)));
}

// Where a value is written; lit while the hand changes it
void well(DrawList &out, Rect r, double radius, const Look &l, bool editing)
{
    const Theme &t = l.theme;
    out.fillRect(r, radius, t.dark.mix(t.window, 0.35));
    out.strokeRect(r.inset(0.5), radius, 1, editing ? l.accent : t.shadow.alpha(0.5));
}

// A round handle: shadow, a domed face and a lit upper edge
void handle(DrawList &out, Point c, double r, const Look &l)
{
    const Theme &t = l.theme;
    circleShadow(out, c, r, t.shadow, 1);
    out.fillCircle(c, r, Paint::linear({c.x, c.y - r}, {c.x, c.y + r}, kWhite, Color::rgb(0xc4c9cf)));
    out.arc(c, r - 0.5, kPi * 1.15, kPi * 0.7, 1, kWhite);
}

} // namespace

void RangeKnob::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Theme &t = l.theme;
    const Rect d = dialRect();
    const Point c = d.center();
    const double R = d.w / 2;
    if (R < 8) return;

    out.text({m_bounds.x, m_bounds.y, m_bounds.w, 16}, label, t.caption, l.muted, Align::Center, Weight::Bold);

    const double ring = std::max(3., d.w / 18);
    const double track = R - ring * 1.7; // inside it, room for the spread ring
    const double n = value.toTravel(value.value());
    const auto angle = [](double travel) { return kDialStart + kDialSweep * travel; };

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
    out.line(from, to, pointer * 2.2, l.accent.alpha(0.22 * l.halo));
    out.line(from, to, pointer, readOnly ? l.muted : l.text);

    if (focused) out.arc(c, R + 2, 0, 2 * kPi, 1.5, l.accent.alpha(0.8));

    // The value, in a small well
    const Rect r = readoutRect();
    well(out, r, r.h / 2, l, isEditing());
    out.value(r, value.text(), t.body - 1, l.text);
    if (hasSpread)
        out.text({r.x, r.bottom() + 2, r.w, 16}, "\xC2\xB1 " + std::to_string(std::lround(m_spread * 100)) + " %", t.caption, l.second);
}

void Slider::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Theme &t = l.theme;
    const Rect tr = trackRect();
    const double r = tr.h / 2;
    if (tr.w < tr.h) return;

    out.text({tr.x + 2, m_bounds.y, m_bounds.w - 2, std::max(0., tr.y - m_bounds.y - 2)}, label, t.caption, l.muted, Align::Left, Weight::Bold);

    out.fillRect(tr, r, Paint::linear({tr.x, tr.y}, {tr.x, tr.bottom()}, t.dark.mix(t.shadow, 0.6), t.dark.mix(t.light, 0.2)));
    out.strokeRect(tr.inset(0.5), r, 1, t.shadow.alpha(0.6));

    const auto xOf = [&](double v) { return tr.x + r + value.toTravel(v) * (tr.w - tr.h); };
    const double x0 = xOf(origin), xv = xOf(value.value());

    // The fill, from the origin to the handle; from the start of the bar it takes its rounded end
    const bool fromStart = value.toTravel(origin) <= 0;
    const double left = fromStart ? tr.x + 2 : std::min(x0, xv);
    const double right = fromStart ? xv + r - 2 : std::max(x0, xv);
    const Rect fill{left, tr.y + 2, right - left, tr.h - 4};
    if (l.halo > 0) out.fillRect(fill.inset(-2), r, l.accent.alpha(0.16 * l.halo));
    out.fillRect(fill, r - 2, Paint::linear({fill.x, tr.y}, {fill.right(), tr.y}, l.accent.mix(t.dark, 0.35), l.accent));

    for (int i = 1; i < ticks; ++i) {
        const double x = tr.x + r + (tr.w - tr.h) * i / ticks;
        out.line({x, tr.y + 5}, {x, tr.bottom() - 5}, 1, t.text.alpha(0.18));
    }
    if (!fromStart) out.line({x0, tr.y + 2}, {x0, tr.bottom() - 2}, 1.5, l.muted);

    const Point at{xv, tr.y + r};
    if (editable() && (hovered || isEditing())) out.fillCircle(at, r + 6, l.accent.alpha(isEditing() ? 0.28 : 0.16));
    if (editable())
        handle(out, at, r + 1, l);
    else
        out.fillCircle(at, r, l.accent);
    out.fillCircle(at, 2.5, l.accent);
    if (focused) out.strokeRect(tr.inset(-3), r + 3, 1.5, l.accent.alpha(0.8));

    const Rect box = readoutRect();
    well(out, box, 6, l, isEditing());
    out.value({box.x + 4, box.y, box.w - 12, box.h}, value.text(), t.body - 1, l.text, Align::Right);
}

void XYPad::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Theme &t = l.theme;
    const Rect a = areaRect();
    if (a.w < 32 || a.h < 32) return;

    out.text({a.x + 2, m_bounds.y, a.w * 0.45, 16}, label, t.caption, l.muted, Align::Left, Weight::Bold);
    out.value({a.x + a.w * 0.45, m_bounds.y, a.w * 0.55 - 2, 16}, x.text() + "   " + y.text(), t.caption, l.text, Align::Right);

    rectShadow(out, a, t.radius + 2, t.shadow, 0.8);
    out.fillRect(a, t.radius + 2, Paint::linear({a.x, a.y}, {a.x, a.bottom()}, t.dark.mix(t.base, 0.25), t.base));

    const Rect in = a.inset(12);
    const Point at{in.x + x.toTravel(x.value()) * in.w, in.bottom() - y.toTravel(y.value()) * in.h};

    // A pool of light around the point
    const double reach = std::min(in.w, in.h) * 0.6;
    out.fillRect(a, t.radius + 2, Paint::radial(at, reach, l.accent.alpha(0.28 * l.halo), l.accent.alpha(0)));

    // A grid of dots, then the two axes through the point
    for (int i = 0; i <= 8; ++i)
        for (int j = 0; j <= 8; ++j) {
            const bool middle = i == 4 || j == 4;
            out.fillCircle({in.x + in.w * i / 8, in.y + in.h * j / 8}, middle ? 1.4 : 1, t.muted.alpha(middle ? 0.45 : 0.22));
        }
    out.line({at.x, a.y + 3}, {at.x, a.bottom() - 3}, 1, l.accent.alpha(0.45));
    out.line({a.x + 3, at.y}, {a.right() - 3, at.y}, 1, l.accent.alpha(0.45));

    out.strokeRect(a.inset(0.5), t.radius + 2, 1, focused ? l.accent : t.light.alpha(0.8));

    const double r = isEditing() ? 10 : hovered && editable() ? 9 : 8;
    if (editable()) {
        out.fillCircle(at, r * 2, Paint::radial(at, r * 2, l.accent.alpha(0.55 * l.halo), l.accent.alpha(0)));
        handle(out, at, r, l);
    } else {
        out.fillCircle(at, r, l.accent);
    }
    out.fillCircle(at, r * 0.45, l.accent);
}

} // namespace pxs::ui
