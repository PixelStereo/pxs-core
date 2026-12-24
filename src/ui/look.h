#pragma once
// What every control's drawing shares: the colours of its state, the shadows, the wells and the handles.
#include <pxs/ui/controls.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace pxs::ui {

inline constexpr double kPi = 3.14159265358979323846;
constexpr double kDialStart = 0.75 * kPi, kDialSweep = 1.5 * kPi; // from lower left, clockwise, to lower right
inline constexpr Color kWhite = Color::rgb(0xffffff);

// One measure for each thing, so that the widgets read as one family
inline constexpr double kCorner = 12;     // every surface and every key
inline constexpr double kSmallCorner = 6; // what is thinner than two corners
inline constexpr double kCap = 11, kHotCap = 13; // the handle, and the handle in the hand
inline constexpr double kWords = 15;      // what a key or a field says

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

// The keyboard's place, the same around everything
inline void ring(DrawList &out, const Look &l, Rect r, double radius)
{
    out.strokeRect(r.inset(-3), radius + 3, 1.5, l.accent.alpha(0.9));
}

// The one handle: a white disc ringed with its colour, glowing. What cannot be taken is a flat dot.
inline void cap(DrawList &out, const Look &l, const Control &c, Point at, double radius, Color colour, bool hot)
{
    if (!c.enabled || c.readOnly) {
        out.fillCircle(at, radius - 2, colour);
        return;
    }
    const double light = hot ? 0.85 : c.hovered ? 0.65 : 0.45;
    out.fillCircle(at, radius * 1.9, Paint::radial(at, radius * 1.9, colour.alpha(light), colour.alpha(0)));
    circleShadow(out, at, radius, l.theme.shadow, 1);
    out.fillCircle(at, radius, Color::rgb(0xf2f2f5));
    out.arc(at, radius - 1.5, 0, 2 * kPi, 3, colour);
}

inline void caption(DrawList &out, const Look &l, Rect bounds, const std::string &label)
{
    out.text({bounds.x + 2, bounds.y, bounds.w - 4, 16}, label, l.theme.caption, l.muted, Align::Left, Weight::Bold);
}

// The surface a control is played or shown on
inline void slab(DrawList &out, const Look &l, Rect r, double radius)
{
    const Theme &t = l.theme;
    out.fillRect(r, radius, Paint::linear({r.x, r.y}, {r.x, r.bottom()}, t.dark.mix(t.base, 0.2), t.base.mix(t.button, 0.5)));
}

// The edge of everything: brighter under the pointer, the accent in the hand
inline Color edge(const Look &l, const Control &c)
{
    if (c.isEditing() || c.pressed()) return l.accent.alpha(0.85);
    return c.hovered && c.enabled && !c.readOnly ? l.theme.muted.alpha(0.8) : l.theme.light.mix(l.theme.muted, 0.18).alpha(0.85);
}

inline void rim(DrawList &out, const Look &l, const Control &c, Rect r, double radius)
{
    out.strokeRect(r.inset(0.5), radius, 1, edge(l, c));
    if (c.focused) ring(out, l, r, radius);
}

// A surface with its grid: the pads, the envelope, the curve
inline void board(DrawList &out, const Look &l, const Control &c, Rect r, int divisions)
{
    slab(out, l, r, kCorner);
    out.pushClip(r, kCorner);
    for (int i = 1; i < divisions; ++i) {
        const double f = static_cast<double>(i) / divisions;
        const Color line = l.theme.light.alpha(2 * i == divisions ? 0.75 : 0.4);
        out.line({r.x + r.w * f, r.y}, {r.x + r.w * f, r.bottom()}, 1, line);
        out.line({r.x, r.y + r.h * f}, {r.right(), r.y + r.h * f}, 1, line);
    }
    out.popClip();
    rim(out, l, c, r, kCorner);
}

// What the finger presses: raised; tinted and outlined when it holds a choice; filled while a momentary one is down
enum class Face { Up, On, Down };

inline void face(DrawList &out, const Look &l, const Control &c, Rect r, double radius, Face state, bool over)
{
    const Theme &t = l.theme;
    over = over && c.enabled && !c.readOnly;
    if (state == Face::Up)
        rectShadow(out, r, radius, t.shadow, 0.6);
    else
        for (int i = 4; i >= 1; --i) out.fillRect(r.inset(-i), radius + i, l.accent.alpha((state == Face::Down ? 0.1 : 0.06) * l.halo + 0.01));
    Color top = t.button.mix(t.light, over ? 0.75 : 0.35), bottom = t.base.mix(t.button, over ? 0.9 : 0.6);
    if (state == Face::On) top = t.base.mix(l.accent, over ? 0.32 : 0.24), bottom = t.base.mix(l.accent, over ? 0.18 : 0.12);
    if (state == Face::Down) top = l.accent.mix(kWhite, 0.18), bottom = l.accent.mix(t.dark, 0.18);
    out.fillRect(r, radius, Paint::linear({r.x, r.y}, {r.x, r.bottom()}, top, bottom));
    const Color line = state == Face::Up ? (over ? t.muted.alpha(0.8) : t.light.alpha(0.8))
                       : state == Face::On ? l.accent
                                           : l.accent.mix(kWhite, 0.3);
    out.strokeRect(r.inset(0.5), radius, state == Face::On ? 1.4 : 1, line);
}

// The groove a slim handle runs in, from a to z, filled from `from` to the handle
inline void groove(DrawList &out, const Look &l, Point a, Point z, Point from, Point to)
{
    const Theme &t = l.theme;
    out.line(a, z, 10, t.shadow.alpha(0.55));
    out.line(a, z, 8, t.dark.mix(t.light, 0.3));
    if (std::abs(to.x - from.x) + std::abs(to.y - from.y) < 0.5) return;
    out.line(from, to, 14, l.accent.alpha(0.18 * l.halo));
    out.line(from, to, 8, Paint::linear(a, z, l.accent.mix(t.dark, 0.3), l.accent));
}

// What a fader or a meter has filled from `rest`, brighter towards its edge, and the edge itself as a line of light
inline void filled(DrawList &out, const Look &l, Rect r, double radius, double t, bool vertical, double halo, double rest = 0)
{
    out.pushClip(r, radius);
    const double lo = std::min(rest, t), span = std::abs(t - rest);
    const Rect fill = vertical ? Rect{r.x, r.bottom() - r.h * (lo + span), r.w, r.h * span} : Rect{r.x + r.w * lo, r.y, r.w * span, r.h};
    const Point from = vertical ? Point{r.x, r.bottom()} : Point{r.x, r.y};
    const Point to = vertical ? Point{r.x, r.y} : Point{r.right(), r.y};
    out.fillRect(fill, 0, Paint::linear(from, to, l.accent.alpha(0.14), l.accent.alpha(0.55)));
    if (t > 0.003) {
        const Point a = vertical ? Point{r.x, r.bottom() - r.h * t} : Point{r.x + r.w * t, r.y};
        const Point b = vertical ? Point{r.right(), a.y} : Point{a.x, r.bottom()};
        out.line(a, b, 10, l.accent.alpha(0.14 * halo));
        out.line(a, b, 6, l.accent.alpha(0.28 * halo));
        out.line(a, b, 2.5, l.accent.mix(kWhite, 0.2));
    }
    out.popClip();
}

} // namespace pxs::ui
