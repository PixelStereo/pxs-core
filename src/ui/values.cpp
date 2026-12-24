#include <pxs/ui/values.h>

#include "arrows.h"
#include "look.h"

#include <algorithm>
#include <cmath>

namespace pxs::ui {
namespace {

// ASCII, the accented letters of Latin-1 and the oe ligature, in UTF-8; other letters stay as they are
void capitals(std::string &s)
{
    for (std::size_t i = 0; i < s.size(); ++i) {
        const auto c = static_cast<unsigned char>(s[i]);
        const auto next = i + 1 < s.size() ? static_cast<unsigned char>(s[i + 1]) : 0U;
        if (c >= 'a' && c <= 'z')
            s[i] = static_cast<char>(c - 'a' + 'A');
        else if (c == 0xC3U && next >= 0xA0U && next <= 0xBEU && next != 0xB7U) // not the division sign
            s[++i] = static_cast<char>(next - 0x20U);
        else if (c == 0xC5U && next == 0x93U)
            s[++i] = static_cast<char>(0x92U);
    }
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

bool Fader::wheel(Point p, double steps, Modifiers m) { return body(label).contains(p) && wheelKeys(steps, m); }

void Fader::apply(Point p, double speed)
{
    const double at = travelAt(p);
    double t = at;
    if (speed != 1) { // ten times faster or slower, from where the level is
        if (m_speed == 1) m_fineTravel = value.toTravel(value.value());
        m_fineTravel = std::clamp(m_fineTravel + (at - m_at) * speed, 0., 1.);
        t = m_fineTravel;
    }
    m_speed = speed;
    m_at = at;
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
    m_speed = 1;
    begin(m.pointer);
    apply(p, 1);
    return true;
}

bool Fader::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    apply(p, m.speed());
    return true;
}

bool Fader::release(Modifiers m)
{
    if (spring && isEditing() && m.pointer == pointer() && value.edit(value.defaultValue)) update();
    return Control::release(m);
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
    if (isEditing() || !editable() || (!direction(k) && k != Key::Reset)) return false;
    instant([&] {
        if (k == Key::Reset)
            value.edit(value.defaultValue);
        else
            nudge(value, direction(k), m.speed());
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
        const double radius = std::min(kCorner, std::min(b.w, b.h) / 2);
        slab(out, l, b, radius);
        const double rest = spring ? value.toTravel(value.defaultValue) : 0;
        filled(out, l, b, radius, at, vertical, halo, rest);
        if (spring) { // where it goes back to
            const double x = b.x + b.w * rest, y = b.bottom() - b.h * rest;
            out.line(vertical ? Point{b.x + 6, y} : Point{x, b.y + 6}, vertical ? Point{b.right() - 6, y} : Point{x, b.bottom() - 6}, 1.5,
                     l.text.alpha(0.5));
        }
        rim(out, l, *this, b, radius);
        if (showValue)
            out.value(vertical ? Rect{b.x + 3, b.bottom() - 20, b.w - 6, 14} : Rect{b.x + 3, b.y, b.w - 6, b.h}, value.text(), t.caption,
                      l.text);
        return;
    }
    const Point a = vertical ? Point{b.center().x, b.bottom() - kSlimInset} : Point{b.x + kSlimInset, b.center().y};
    const Point z = vertical ? Point{b.center().x, b.y + kSlimInset} : Point{b.right() - kSlimInset, b.center().y};
    const Point cap{a.x + (z.x - a.x) * at, a.y + (z.y - a.y) * at};
    groove(out, l, a, z, a, cap);
    pxs::ui::cap(out, l, *this, cap, isEditing() ? kHotCap : kCap, l.accent, isEditing());
    if (focused) ring(out, l, b, kCorner);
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

bool Stepper::wheel(Point p, double steps, Modifiers m) { return body(label).contains(p) && wheelKeys(steps, m); }

Cursor Stepper::cursor(Point p) const
{
    if (!editable()) return Cursor::Default;
    if (minusRect().contains(p) || plusRect().contains(p)) return Cursor::Hand;
    return textRect().contains(p) ? (isEditing() ? Cursor::Horizontal : Cursor::Text) : Cursor::Default;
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
    if (!direction) {
        if (!textRect().contains(p)) return false;
        m_direction = 0; // a drag on the number: right is more, Shift ten times faster, Alt+Shift ten times slower
        m_pressValue = m_base = value.value();
        m_dragFrom = p.x;
        m_speed = m.speed();
        begin(m.pointer);
        return true;
    }
    m_direction = direction;
    m_pressValue = value.value();
    m_held = 0;
    m_next = kRepeatDelay + kRepeatPeriod;
    begin(m.pointer);
    step(direction);
    return true;
}

bool Stepper::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    if (m_direction != 0) return true;
    if (m.speed() != m_speed) { // from here on, faster or slower: nothing jumps
        m_speed = m.speed();
        m_base = value.value();
        m_dragFrom = p.x;
    }
    const double steps = std::round((p.x - m_dragFrom) / kPixelsPerStep * m_speed);
    if (value.edit(m_base + steps * stepSize())) {
        haptic(Haptic::Tick);
        update();
    }
    return true;
}

bool Stepper::tick(double dt)
{
    if (!isEditing() || m_direction == 0 || !editable() || !std::isfinite(dt) || dt <= 0) return false;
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
    if (isEditing() || !editable() || (!direction(k) && k != Key::Reset)) return false;
    instant([&] { value.edit(k == Key::Reset ? value.defaultValue : value.value() + direction(k) * stepSize()); });
    return true;
}

void Stepper::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Theme &t = l.theme;
    const Rect b = body(label), minus = minusRect();
    if (minus.w < 8) return;
    caption(out, l, m_bounds, label);
    for (const int direction : {-1, 1}) {
        const Rect r = direction < 0 ? minus : plusRect();
        const bool down = isEditing() && m_direction == direction;
        const Point c = r.center();
        face(out, l, *this, r, r.w / 2, down ? Face::Down : Face::Up, hovered && r.contains(pointerAt));
        const double s = r.w * 0.19;
        const Color ink = down ? t.dark : l.text;
        out.line({c.x - s, c.y}, {c.x + s, c.y}, 2, ink);
        if (direction > 0) out.line({c.x, c.y - s}, {c.x, c.y + s}, 2, ink);
    }
    const Rect mid = textRect();
    out.value(mid, value.text(), std::min(28., mid.h * 0.6), l.text);
    if (focused) ring(out, l, b, kCorner);
}

// --- the views

void Readout::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect b = body(label);
    if (b.w < 8 || b.h < 8) return;
    caption(out, l, m_bounds, label);
    out.value(b, text.empty() ? value.text() : text, std::min(28., b.h * 0.6), l.accent);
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
    const double radius = std::min(kCorner, std::min(b.w, b.h) / 2);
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
    slab(out, l, b, kCorner);
    if (m_history.size() > 1) {
        std::vector<Point> line;
        line.reserve(m_history.size() + 2);
        for (std::size_t i = 0; i < m_history.size(); ++i)
            line.push_back({b.x + b.w * static_cast<double>(i) / (kSamples - 1), b.bottom() - 3 - m_history[i] * (b.h - 6)});
        std::vector<Point> area = line;
        area.push_back({line.back().x, b.bottom()});
        area.push_back({b.x, b.bottom()});
        out.pushClip(b, kCorner);
        out.polygon(std::move(area), Paint::linear({b.x, b.y}, {b.x, b.bottom()}, l.accent.alpha(0.28), l.accent.alpha(0.03)));
        out.polyline(line, 5, l.accent.alpha(0.18));
        out.polyline(std::move(line), 1.8, l.accent);
        out.popClip();
    }
    rim(out, l, *this, b, kCorner);
}

void Section::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect b = bounds();
    if (b.w < 8 || b.h < 14) return;
    std::string name = label;
    capitals(name);
    out.text({b.x + 2, b.y, b.w - 4, b.h - 4}, std::move(name), theme.caption + 1, l.muted, Align::Left, Weight::Bold);
    out.line({b.x, b.bottom() - 1}, {b.right(), b.bottom() - 1}, 1, theme.light);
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

void FadeProgress::paint(const Theme &theme, DrawList &out) const
{
    const auto r = bounds();
    if (r.w <= 0 || r.h <= 0) return;
    const auto wait = std::max(0., delay);
    const auto total = wait + std::max(0., duration);
    const auto amount = total > 0 ? std::clamp(std::max(0., elapsed) / total, 0., 1.) : 1.;
    const double radius = std::min(r.h / 2, 3.);
    out.fillRect(r, radius, theme.dark);
    if (amount > 0)
        out.fillRect({r.x, r.y, r.w * amount, r.h}, radius, elapsed < wait ? theme.secondaryAccent : theme.accent);
    if (wait > 0 && wait < total)
        out.fillRect({r.x + (r.w - 1) * wait / total, r.y, 1, r.h}, 0, theme.text);
}

} // namespace pxs::ui
