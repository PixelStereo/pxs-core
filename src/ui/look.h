#pragma once
// What every control's drawing shares: the colours of its state, the shadows, the wells and the handles.
#include <pxs/ui/controls.h>

#include <cmath>
#include <string>

namespace pxs::ui {

inline constexpr double kPi = 3.14159265358979323846;
constexpr double kDialStart = 0.75 * kPi, kDialSweep = 1.5 * kPi; // from lower left, clockwise, to lower right
inline constexpr Color kWhite = Color::rgb(0xffffff);

// The colours of one control in its state
struct Look {
    Theme theme;
    Color accent, second, text, muted;
    double halo; // strength of the glow: more under the hand, none when disabled
};

inline Look look(const Theme &t, const Control &c)
{
    Look l{t, c.accent.value_or(t.accent), t.secondaryAccent, t.text, t.muted, c.isEditing() ? 1. : c.hovered ? 0.7 : 0.4};
    if (!c.enabled) {
        l.accent = t.muted.mix(t.window, 0.55);
        l.second = l.accent;
        l.text = l.muted = t.muted.mix(t.window, 0.45);
        l.halo = 0;
    } else if (c.readOnly) {
        l.accent = l.accent.mix(t.muted, 0.45);
        l.second = t.secondaryAccent.mix(t.muted, 0.45);
        l.halo = 0;
    }
    return l;
}

// A circular soft shadow, falling below
inline void circleShadow(DrawList &out, Point c, double r, Color colour, double strength)
{
    const Point at{c.x, c.y + r * 0.14};
    for (int i = 5; i >= 1; --i)
        out.fillCircle(at, r + i * r * 0.035, colour.alpha(strength * 0.11));
}

inline void rectShadow(DrawList &out, Rect r, double radius, Color colour, double strength)
{
    for (int i = 4; i >= 1; --i) {
        Rect s = r.inset(-i);
        s.y += 2;
        out.fillRect(s, radius + i, colour.alpha(strength * 0.1));
    }
}

// An arc of light: two wide faint passes, then the line itself
inline void glowArc(DrawList &out, Point c, double r, double start, double sweep, double width, Color colour, double halo)
{
    if (halo > 0) {
        out.arc(c, r, start, sweep, width * 2.6, colour.alpha(0.10 * halo));
        out.arc(c, r, start, sweep, width * 1.7, colour.alpha(0.20 * halo));
    }
    out.arc(c, r, start, sweep, width,
            Paint::linear({c.x - r, c.y + r}, {c.x + r, c.y - r}, colour.mix(Color::rgb(0x000000), 0.14), colour.mix(kWhite, 0.18)));
}

// Where a value is written; lit while the hand changes it
inline void well(DrawList &out, Rect r, double radius, const Look &l, bool editing)
{
    const Theme &t = l.theme;
    out.fillRect(r, radius, t.dark.mix(t.window, 0.35));
    out.strokeRect(r.inset(0.5), radius, 1, editing ? l.accent : t.shadow.alpha(0.5));
}

// A round handle: shadow, a domed face and a lit upper edge
inline void handle(DrawList &out, Point c, double r, const Look &l)
{
    const Theme &t = l.theme;
    circleShadow(out, c, r, t.shadow, 1);
    out.fillCircle(c, r, Paint::linear({c.x, c.y - r}, {c.x, c.y + r}, kWhite, Color::rgb(0xc4c9cf)));
    out.arc(c, r - 0.5, kPi * 1.15, kPi * 0.7, 1, kWhite);
}

inline void caption(DrawList &out, const Look &l, Rect bounds, const std::string &label)
{
    out.text({bounds.x + 2, bounds.y, bounds.w - 4, 16}, label, l.theme.caption, l.muted, Align::Left, Weight::Bold);
}

// The surface a control is drawn on
inline void slab(DrawList &out, const Look &l, Rect r, double radius)
{
    const Theme &t = l.theme;
    out.fillRect(r, radius, Paint::linear({r.x, r.y}, {r.x, r.bottom()}, t.dark.mix(t.base, 0.2), t.base.mix(t.button, 0.5)));
}

inline void rim(DrawList &out, const Look &l, const Control &c, Rect r, double radius)
{
    out.strokeRect(r.inset(0.5), radius, 1, c.focused ? l.accent : l.theme.light.alpha(0.8));
}

// What a fader or a meter has filled, brighter towards its edge, and the edge itself as a line of light
inline void filled(DrawList &out, const Look &l, Rect r, double radius, double t, bool vertical, double halo)
{
    out.pushClip(r, radius);
    const Rect fill = vertical ? Rect{r.x, r.bottom() - r.h * t, r.w, r.h * t} : Rect{r.x, r.y, r.w * t, r.h};
    const Point from = vertical ? Point{r.x, r.bottom()} : Point{r.x, r.y};
    const Point to = vertical ? Point{r.x, r.y} : Point{r.right(), r.y};
    out.fillRect(fill, 0, Paint::linear(from, to, l.accent.alpha(0.14), l.accent.alpha(0.55)));
    if (t > 0.003) {
        const Point a = vertical ? Point{r.x, fill.y} : Point{fill.right(), r.y};
        const Point b = vertical ? Point{r.right(), fill.y} : Point{fill.right(), r.bottom()};
        out.line(a, b, 10, l.accent.alpha(0.14 * halo));
        out.line(a, b, 6, l.accent.alpha(0.28 * halo));
        out.line(a, b, 2.5, l.accent.mix(kWhite, 0.2));
    }
    out.popClip();
}

} // namespace pxs::ui
