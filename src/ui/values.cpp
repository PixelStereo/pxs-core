#include <pxs/ui/values.h>

#include "look.h"

#include <algorithm>
#include <cmath>

namespace pxs::ui {
namespace {

// The arrows move by 2 % of the travel (Shift: 0.2 %), and at least by one step
void nudge(Number &n, int direction, bool fine)
{
    const double before = n.value();
    if (n.whole && n.step <= 0)
        n.edit(before + direction);
    else if (!n.edit(n.fromTravel(n.toTravel(before) + direction * (fine ? 0.002 : 0.02))))
        n.edit(before + direction * (n.step > 0 ? n.step : std::pow(10., -n.decimals)));
}

int arrow(Key k)
{
    if (k == Key::Up || k == Key::Right) return 1;
    return k == Key::Down || k == Key::Left ? -1 : 0;
}

void caption(DrawList &out, const Look &l, Rect bounds, const std::string &label)
{
    out.text({bounds.x + 2, bounds.y, bounds.w - 4, 16}, label, l.theme.caption, l.muted, Align::Left, Weight::Bold);
}

// The surface a control is drawn on
void slab(DrawList &out, const Look &l, Rect r, double radius)
{
    const Theme &t = l.theme;
    out.fillRect(r, radius, Paint::linear({r.x, r.y}, {r.x, r.bottom()}, t.dark.mix(t.base, 0.2), t.base.mix(t.button, 0.5)));
}

void rim(DrawList &out, const Look &l, const Control &c, Rect r, double radius)
{
    out.strokeRect(r.inset(0.5), radius, 1, c.focused ? l.accent : l.theme.light.alpha(0.8));
}

// What a fader or a meter has filled, brighter towards its edge, and the edge itself as a line of light
void filled(DrawList &out, const Look &l, Rect r, double radius, double t, bool vertical, double halo)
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

} // namespace

// --- Fader

double Fader::travelAt(Point p) const
{
    const Rect b = body(label);
    const double inset = style == Style::Slim ? kSlimInset : 0;
    const double length = std::max(1., (vertical ? b.h : b.w) - 2 * inset);
    return std::clamp(((vertical ? b.bottom() - p.y : p.x - b.x) - inset) / length, 0., 1.);
}

void Fader::apply(Point p)
{
    const double t = travelAt(p);
    const int end = t <= 0.001 ? -1 : t >= 0.999 ? 1 : 0;
    if (end != 0 && end != m_end) haptic(Haptic::Tick);
    m_end = end;
    if (value.edit(value.fromTravel(t))) update();
}

bool Fader::press(Point p, Modifiers m)
{
    if (isEditing() || !editable() || !body(label).contains(p)) return false;
    m_pressValue = value.value();
    m_end = 0;
    begin(m.pointer);
    apply(p);
    return true;
}

bool Fader::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    apply(p);
    return true;
}

bool Fader::doubleClick(Point p, Modifiers)
{
    if (isEditing() || !editable() || !body(label).contains(p)) return false;
    instant([&] { value.edit(value.defaultValue); });
    return true;
}

bool Fader::key(Key k, Modifiers m)
{
    if (k == Key::Escape) return cancel();
    if (isEditing() || !editable() || (!arrow(k) && k != Key::Reset)) return false;
    instant([&] {
        if (k == Key::Reset)
            value.edit(value.defaultValue);
        else
            nudge(value, arrow(k), m.fine);
    });
    return true;
}

void Fader::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Theme &t = l.theme;
    const Rect b = body(label);
    if (b.w < 12 || b.h < 12) return;
    caption(out, l, m_bounds, label);
    const double at = value.toTravel(value.value());
    const double halo = enabled ? (isEditing() ? 1. : hovered && editable() ? 0.75 : 0.5) : 0;

    if (style == Style::Slab) {
        const double radius = std::min(12., std::min(b.w, b.h) / 2);
        slab(out, l, b, radius);
        filled(out, l, b, radius, at, vertical, halo);
        rim(out, l, *this, b, radius);
        if (showValue)
            out.value(vertical ? Rect{b.x + 3, b.bottom() - 20, b.w - 6, 14} : Rect{b.x + 3, b.y, b.w - 6, b.h}, value.text(), t.caption,
                      l.text);
        return;
    }
    const Point a = vertical ? Point{b.center().x, b.bottom() - kSlimInset} : Point{b.x + kSlimInset, b.center().y};
    const Point z = vertical ? Point{b.center().x, b.y + kSlimInset} : Point{b.right() - kSlimInset, b.center().y};
    const Point cap{a.x + (z.x - a.x) * at, a.y + (z.y - a.y) * at};
    out.line(a, z, 10, t.shadow.alpha(0.55));
    out.line(a, z, 8, t.dark.mix(t.light, 0.3));
    if (at > 0.002) {
        out.line(a, cap, 14, l.accent.alpha(0.18 * halo));
        out.line(a, cap, 8, Paint::linear(a, z, l.accent.mix(t.dark, 0.3), l.accent));
    }
    const double r = isEditing() ? 13 : 11;
    if (editable()) {
        out.fillCircle(cap, r + 5, Paint::radial(cap, r + 7, l.accent.alpha(0.55 * halo), l.accent.alpha(0)));
        handle(out, cap, r, l);
    } else {
        out.fillCircle(cap, r, l.accent);
    }
    out.arc(cap, r - 1.5, 0, 2 * kPi, 3, l.accent);
    if (focused) out.strokeRect(b.inset(1), 10, 1.5, l.accent.alpha(0.8));
}

// --- Stepper

Rect Stepper::minusRect() const
{
    const Rect b = body(label);
    const double d = std::max(0., std::min({46., b.h, b.w / 3}));
    return {b.x, b.center().y - d / 2, d, d};
}

Rect Stepper::plusRect() const
{
    Rect r = minusRect();
    r.x = body(label).right() - r.w;
    return r;
}

Rect Stepper::textRect() const
{
    const Rect b = body(label), m = minusRect();
    return {m.right() + 4, b.y, std::max(0., b.w - 2 * m.w - 8), b.h};
}

double Stepper::stepSize() const
{
    if (value.step > 0) return value.step;
    return value.whole ? 1 : std::pow(10., -std::clamp(value.decimals, 0, 12));
}

bool Stepper::step(int direction)
{
    if (!value.edit(value.value() + direction * stepSize())) return false;
    haptic(Haptic::Tick);
    update();
    return true;
}

bool Stepper::press(Point p, Modifiers m)
{
    if (isEditing() || !editable()) return false;
    const int direction = minusRect().contains(p) ? -1 : plusRect().contains(p) ? 1 : 0;
    if (!direction) return false;
    m_direction = direction;
    m_pressValue = value.value();
    m_held = 0;
    m_next = kRepeatDelay + kRepeatPeriod;
    begin(m.pointer);
    step(direction);
    return true;
}

bool Stepper::move(Point p, Modifiers m) { return movable(p, m.pointer); }

bool Stepper::tick(double dt)
{
    if (!isEditing() || !editable() || !std::isfinite(dt) || dt <= 0) return false;
    m_held += std::min(dt, 0.25); // a stalled host does not leap
    bool changed = false;
    while (m_held >= m_next) {
        changed = step(m_direction) || changed;
        m_next += kRepeatPeriod;
    }
    return changed;
}

bool Stepper::key(Key k, Modifiers)
{
    if (k == Key::Escape) return cancel();
    if (isEditing() || !editable() || (!arrow(k) && k != Key::Reset)) return false;
    instant([&] { value.edit(k == Key::Reset ? value.defaultValue : value.value() + arrow(k) * stepSize()); });
    return true;
}

void Stepper::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Theme &t = l.theme;
    const Rect minus = minusRect();
    if (minus.w < 8) return;
    caption(out, l, m_bounds, label);
    for (const int direction : {-1, 1}) {
        const Rect r = direction < 0 ? minus : plusRect();
        const bool down = isEditing() && m_direction == direction;
        const Point c = r.center();
        const double radius = r.w / 2 - 1;
        if (!down) circleShadow(out, c, radius, t.shadow, 0.8);
        out.fillCircle(c, radius, Paint::linear({c.x, r.y}, {c.x, r.bottom()}, down ? l.accent : t.button.mix(t.light, 0.5),
                                                down ? l.accent.mix(t.dark, 0.3) : t.button));
        out.arc(c, radius - 0.5, kPi * 1.15, kPi * 0.7, 1, kWhite.alpha(0.2));
        const double s = radius * 0.38;
        const Color ink = down ? t.dark : l.text;
        out.line({c.x - s, c.y}, {c.x + s, c.y}, 2, ink);
        if (direction > 0) out.line({c.x, c.y - s}, {c.x, c.y + s}, 2, ink);
    }
    const Rect mid = textRect();
    out.value(mid, value.text(), std::min(26., mid.h * 0.6), l.accent);
    if (focused) out.strokeRect(mid.inset(1), 8, 1.5, l.accent.alpha(0.8));
}

// --- the views

void Readout::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect b = body(label);
    if (b.w < 8 || b.h < 8) return;
    caption(out, l, m_bounds, label);
    out.value(b, text.empty() ? value.text() : text, std::min(30., b.h * 0.65), l.accent);
}

bool Meter::tick(double dt)
{
    if (!std::isfinite(dt) || dt < 0) return false;
    const double now = level();
    const double before = m_peak;
    m_peak = std::max(now, m_peak - kFall * std::min(dt, 0.25));
    const bool changed = now != m_shown || m_peak != before;
    m_shown = now;
    return changed;
}

void Meter::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect b = body(label);
    if (b.w < 6 || b.h < 6) return;
    caption(out, l, m_bounds, label);
    const double radius = std::min(10., std::min(b.w, b.h) / 2);
    slab(out, l, b, radius);
    filled(out, l, b, radius, level(), vertical, enabled ? 0.4 : 0);
    const double top = peak();
    out.pushClip(b, radius);
    if (vertical) {
        const double y = b.bottom() - b.h * top;
        out.line({b.x, y}, {b.right(), y}, 6, l.accent.alpha(0.3));
        out.line({b.x, y}, {b.right(), y}, 2.5, l.accent);
    } else {
        const double x = b.x + b.w * top;
        out.line({x, b.y}, {x, b.bottom()}, 6, l.accent.alpha(0.3));
        out.line({x, b.y}, {x, b.bottom()}, 2.5, l.accent);
    }
    out.popClip();
    rim(out, l, *this, b, radius);
}

bool Graph::tick(double dt)
{
    if (!std::isfinite(dt) || dt <= 0) return false;
    m_due += std::min(dt, 0.25);
    bool changed = false;
    const int due = static_cast<int>((m_due + 1e-9) / kPeriod);
    m_due -= due * kPeriod;
    for (int i = 0; i < due; ++i) {
        m_history.push_back(value.toTravel(value.value()));
        if (m_history.size() > kSamples) m_history.erase(m_history.begin());
        changed = true;
    }
    return changed;
}

void Graph::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect b = body(label);
    if (b.w < 16 || b.h < 16) return;
    caption(out, l, m_bounds, label);
    slab(out, l, b, 10);
    if (m_history.size() > 1) {
        std::vector<Point> line;
        line.reserve(m_history.size() + 2);
        for (std::size_t i = 0; i < m_history.size(); ++i)
            line.push_back({b.x + b.w * static_cast<double>(i) / (kSamples - 1), b.bottom() - 3 - m_history[i] * (b.h - 6)});
        std::vector<Point> area = line;
        area.push_back({line.back().x, b.bottom()});
        area.push_back({b.x, b.bottom()});
        out.pushClip(b, 10);
        out.polygon(std::move(area), Paint::linear({b.x, b.y}, {b.x, b.bottom()}, l.accent.alpha(0.28), l.accent.alpha(0.03)));
        out.polyline(line, 5, l.accent.alpha(0.18));
        out.polyline(std::move(line), 1.8, l.accent);
        out.popClip();
    }
    rim(out, l, *this, b, 10);
}

bool Led::tick(double dt)
{
    if (m_flash <= 0 || !std::isfinite(dt) || dt <= 0) return false;
    m_flash -= dt;
    if (m_flash > 0) return false;
    m_flash = 0;
    return true;
}

void Led::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Theme &t = l.theme;
    const Rect b = body(label);
    const double r = std::min(17., std::min(b.w, b.h) / 2);
    if (r < 3) return;
    caption(out, l, m_bounds, label);
    const Point c = b.center();
    const bool on = lit();
    if (on && enabled) out.fillCircle(c, r * 1.9, Paint::radial(c, r * 1.9, l.accent.alpha(0.6), l.accent.alpha(0)));
    out.fillCircle(c, r, t.shadow.alpha(0.7));
    out.fillCircle(c, r - 1.5,
                   Paint::radial({c.x, c.y - r * 0.4}, r * 1.5, on ? l.accent.mix(kWhite, 0.55) : t.button.mix(t.light, 0.3),
                                 on ? l.accent : t.dark));
    out.arc(c, r - 2.5, kPi * 1.15, kPi * 0.7, 1.2, kWhite.alpha(on ? 0.6 : 0.15));
}

} // namespace pxs::ui
