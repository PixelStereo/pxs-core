#include <pxs/ui/controls.h>

#include "arrows.h"
#include "../detail/text.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <locale>
#include <sstream>

namespace pxs::ui {

// --- Control

void Control::begin(int pointer)
{
    if (m_editing) return;
    m_editing = true;
    m_pointer = pointer;
    if (onEdit) onEdit(Edit::Begin);
}

void Control::update() const
{
    m_updated = true;
    if (onEdit) onEdit(Edit::Update);
}

void Control::end()
{
    if (!m_editing) return;
    m_editing = false;
    if (onEdit) onEdit(Edit::End);
}

void Control::instant(const std::function<void()> &change)
{
    if (onEdit) onEdit(Edit::Begin);
    m_updated = false;
    change();
    if (!m_updated) update(); // End only closes the gesture: the value is said the way a drag says it
    if (onEdit) onEdit(Edit::End);
}

bool Control::movable(Point p, int pointer)
{
    if (!m_editing || pointer != m_pointer || !std::isfinite(p.x) || !std::isfinite(p.y)) return false;
    if (editable()) return true;
    cancel();
    return false;
}

bool Control::release(Modifiers m)
{
    if (!m_editing || m.pointer != m_pointer) return false;
    end();
    return true;
}

bool Control::cancel()
{
    if (!m_editing) return false;
    restore();
    m_editing = false;
    if (onEdit) onEdit(Edit::Cancel);
    return true;
}

const std::string &Control::captionText() const
{
    static const std::string none;
    return none;
}

std::string Control::entryText()
{
    const std::vector<Number *> all = numbers();
    return all.size() == 1 ? all.front()->text() : std::string();
}

bool Control::resetToDefault()
{
    if (isEditing() || !editable()) return false;
    const std::vector<Number *> all = numbers();
    if (all.empty()) return false;
    instant([&] {
        for (Number *n : all) n->edit(n->defaultValue);
    });
    return true;
}

Rect Control::body(const std::string &caption) const
{
    const double top = caption.empty() ? 0 : 20;
    return {m_bounds.x, m_bounds.y + top, m_bounds.w, std::max(0., m_bounds.h - top)};
}

int Control::notches(double steps)
{
    if (!std::isfinite(steps)) return 0;
    m_wheel = std::clamp(m_wheel + steps, -20., 20.);
    const int whole = static_cast<int>(m_wheel);
    m_wheel -= whole;
    return whole;
}

bool Control::wheelKeys(double steps, Modifiers m)
{
    if (isEditing() || !editable()) return false;
    const int n = notches(steps);
    for (int i = 0; i < std::abs(n); ++i) key(n > 0 ? Key::Up : Key::Down, m);
    return true;
}

bool Opener::press(Point p, Modifiers m)
{
    if (m_pressed || !editable() || !hit(p)) return false;
    m_pressed = m_inside = true;
    m_finger = m.pointer;
    return true;
}

bool Opener::move(Point p, Modifiers m)
{
    if (!m_pressed || m.pointer != m_finger) return false;
    m_inside = hit(p);
    return true;
}

bool Opener::release(Modifiers m)
{
    if (!m_pressed || m.pointer != m_finger) return false;
    m_pressed = false;
    if (m_inside && editable()) open();
    return true;
}

bool Opener::cancel()
{
    if (!m_pressed) return false;
    m_pressed = false;
    return true;
}

Cursor Control::cursor(Point p) const
{
    if (m_editing) return dragCursor();
    if (!editable()) return Cursor::Default;
    if (textRect().contains(p) && textRect().w > 0) return Cursor::Text;
    return dragRect().contains(p) ? dragCursor() : Cursor::Default;
}

bool Control::commitNumber(Number &n, std::string_view typed)
{
    double v = 0;
    if (isEditing() || !editable() || !n.parse(typed, v)) return false;
    instant([&] { n.edit(v); });
    return true;
}

// --- Number

namespace {

// The decimals that write v exactly; 4 for what no short decimal writes (a third)
int decimalsOf(double v)
{
    double scale = 1;
    for (int d = 0; d <= 9; ++d, scale *= 10)
        if (std::abs(v * scale - std::round(v * scale)) <= 1e-12 * std::max(1., std::abs(v * scale))) return d;
    return 4;
}

} // namespace

void Number::setRange(double min, double max)
{
    if (!std::isfinite(min)) min = 0;
    if (!std::isfinite(max) || max <= min) max = min + 1;
    range.min = min;
    range.max = max;
    m_limits.reset();
    defaultValue = std::clamp(defaultValue, min, max);
    m_value = std::clamp(m_value, min, max);
    if (step > 0) decimals = std::max(decimals, decimalsOf(min)); // the grid starts at min: it may need more decimals
}

void Number::setLimits(double lowest, double highest)
{
    if (!std::isfinite(lowest) || !std::isfinite(highest)) return;
    m_limits.emplace(lowest, std::max(lowest, highest));
    m_value = limited(m_value);
}

double Number::limited(double v) const
{
    return m_limits ? std::clamp(v, m_limits->first, m_limits->second) : std::clamp(v, range.min, range.max);
}

void Number::setStep(double s)
{
    step = std::isfinite(s) && s > 0 ? s : 0;
    if (step > 0) decimals = std::max(decimalsOf(step), decimalsOf(range.min));
    rounded = true;
}

double Number::value() const
{
    if (binding.get) {
        const double v = binding.get();
        return std::isfinite(v) ? limited(v) : range.min;
    }
    return limited(m_value);
}

void Number::setValue(double v)
{
    if (!std::isfinite(v)) return;
    v = limited(v);
    if (binding.set)
        binding.set(v);
    else
        m_value = v;
}

bool Number::edit(double v)
{
    if (!std::isfinite(v)) return false;
    const bool stepped = std::isfinite(step) && step > 0;
    if (stepped) v = range.min + std::round((v - range.min) / step) * step;
    // on a step, only the noise of the arithmetic is rounded away: the decimals shown must not move a value off its grid
    const double q = std::pow(10., whole ? 0 : stepped ? 12 : std::clamp(decimals, 0, 12));
    if (rounded || whole) v = std::round(v * q) / q;
    v = limited(v);
    if (v == value()) return false;
    setValue(v);
    return true;
}

static double usable(double skew) { return std::isfinite(skew) && skew > 0 ? skew : 1.; }

double Number::toTravel(double v) const { return std::pow(range.toFraction(v), 1. / usable(skew)); }

double Number::fromTravel(double t) const
{
    return range.fromFraction(std::pow(std::clamp(t, 0., 1.), usable(skew)));
}

namespace {
std::atomic<char> g_separator{'.'};
}

void setDecimalSeparator(char separator) { g_separator = separator == ',' ? ',' : '.'; }
char decimalSeparator() { return g_separator; }

// The classic locale both ways: a host that sets the user's (Qt does) must not change what is shown or understood
std::string Number::text() const
{
    double v = value();
    const int d = whole ? 0 : std::clamp(decimals, 0, 12);
    if (std::abs(v) < 0.5 * std::pow(10., -d)) v = 0; // never "-0.00"
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.precision(d);
    out << std::fixed << v;
    std::string words = out.str();
    std::replace(words.begin(), words.end(), '.', decimalSeparator());
    return words + suffix;
}

bool Number::parse(std::string_view typed, double &out) const
{
    std::string s(core::detail::trimmed(typed));
    const std::string_view unit = core::detail::trimmed(suffix); // "4s" as well as "4 s"
    if (s.size() > unit.size() && s.compare(s.size() - unit.size(), unit.size(), unit) == 0) s.erase(s.size() - unit.size());
    std::replace(s.begin(), s.end(), ',', '.');
    std::istringstream in(s);
    in.imbue(std::locale::classic());
    double v = 0;
    if (!(in >> v) || !std::isfinite(v)) return false;
    if (!(in >> std::ws).eof()) return false;
    out = v;
    return true;
}

// --- Input of the knob

Rect RangeKnob::dialRect() const
{
    const Rect b = body(label);
    const double under = (valueInside ? 0 : 1) + (hasSpread ? 1 : 0);
    const double d = std::max(0., std::min(b.w - 8, b.h - 2 - under * 20));
    return {b.center().x - d / 2, b.y + (under == 0 ? (b.h - d) / 2 : 0), d, d};
}

Rect RangeKnob::readoutRect() const
{
    const Rect d = dialRect();
    if (valueInside) return {d.center().x - d.w * 0.3, d.center().y - 9, d.w * 0.6, 18};
    const double w = std::min(m_bounds.w, 84.);
    return {m_bounds.center().x - w / 2, d.bottom() + 2, w, 18};
}

void RangeKnob::setSpread(double fraction)
{
    if (std::isfinite(fraction)) m_spread = std::clamp(fraction, 0., 1.);
}

bool RangeKnob::editSpread(double f)
{
    f = std::clamp(f, 0., 1.);
    if (f == m_spread) return false;
    m_spread = f;
    return true;
}

Rect RangeKnob::spreadRect() const
{
    if (!hasSpread) return {};
    const Rect r = readoutRect();
    return {r.x, r.bottom() + 2, r.w, 26};
}

Cursor RangeKnob::cursor(Point p) const
{
    return !isEditing() && editable() && spreadRect().contains(p) ? Cursor::Vertical : Control::cursor(p);
}

bool RangeKnob::wheel(Point p, double steps, Modifiers m)
{
    if (spreadRect().contains(p)) m.alt = true;
    else if (!dialRect().contains(p)) return false;
    return wheelKeys(steps, m);
}

bool RangeKnob::press(Point p, Modifiers m)
{
    const bool onSpread = spreadRect().contains(p);
    if (isEditing() || !editable() || (!onSpread && !dialRect().contains(p))) return false;
    m_press = m_last = p;
    m_speed = m.speed();
    m_dragSpread = onSpread || (hasSpread && m.spread());
    m_pressValue = value.value();
    m_pressTravel = value.toTravel(m_pressValue);
    m_pressSpread = m_spread;
    m_baseTravel = m_pressTravel;
    m_baseSpread = m_spread;
    begin(m.pointer);
    return true;
}

bool RangeKnob::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    if (m.speed() != m_speed) { // from here on, faster or slower: nothing jumps
        m_speed = m.speed();
        m_press = m_last;
        m_baseTravel = value.toTravel(value.value());
        m_baseSpread = m_spread;
    }
    m_last = p;
    const double d = (m_press.y - p.y) / std::max(1., travel) * m.speed();
    if (m_dragSpread ? editSpread(m_baseSpread + d) : value.edit(value.fromTravel(m_baseTravel + d))) update();
    return true;
}

bool RangeKnob::doubleClick(Point p, Modifiers m)
{
    const bool onSpread = spreadRect().contains(p);
    if (isEditing() || !editable() || (!onSpread && !dialRect().contains(p))) return false;
    instant([&] {
        if (onSpread || (hasSpread && m.spread()))
            editSpread(0);
        else
            value.edit(value.defaultValue);
    });
    return true;
}

bool RangeKnob::key(Key k, Modifiers m)
{
    if (k == Key::Escape) return cancel();
    if (!editable() || isEditing()) return false;
    const int dir = direction(k);
    if (!dir && k != Key::Reset) return false;
    instant([&] {
        if (k == Key::Reset)
            value.edit(value.defaultValue);
        else if (hasSpread && m.spread())
            editSpread(m_spread + dir * 0.02 * m.speed());
        else
            nudge(value, dir, m.speed());
    });
    return true;
}

void RangeKnob::restore()
{
    if (m_dragSpread)
        m_spread = m_pressSpread;
    else
        value.setValue(m_pressValue);
}

// --- Input of the slider

// A narrow slider keeps most of its width for the bar
double Slider::readoutRoom() const { return std::clamp(readoutWidth, 0., std::max(0., m_bounds.w * 0.4)); }

double Slider::inset() const { return style == Style::Bar ? 0 : trackRect().h / 2; } // the handle stays inside the bar

Rect Slider::trackRect() const
{
    if (style == Style::Bar) return m_bounds;
    // centred under the caption
    return {m_bounds.x, m_bounds.y + std::max(0., 20 + (m_bounds.h - 36) / 2 - 2), std::max(0., m_bounds.w - readoutRoom() - 8), 16};
}

Rect Slider::readoutRect() const
{
    if (style == Style::Bar) return {};
    const Rect t = trackRect();
    return {m_bounds.right() - readoutRoom(), t.y - 2, readoutRoom(), 20};
}

double Slider::valueAt(double x) const
{
    const Rect t = trackRect();
    return value.fromTravel((x - t.x - inset()) / std::max(1., t.w - 2 * inset()));
}

bool Slider::wheel(Point p, double steps, Modifiers m) { return m_bounds.contains(p) && wheelKeys(steps, m); }

bool Slider::press(Point p, Modifiers m)
{
    const Rect hit{trackRect().x, m_bounds.y, trackRect().w, m_bounds.h}; // the whole row: a finger is wide
    if (isEditing() || !editable() || !hit.contains(p)) return false;
    m_pressValue = value.value();
    m_at = value.toTravel(valueAt(p.x));
    m_speed = 1;
    begin(m.pointer);
    if (value.edit(valueAt(p.x))) update(); // a jump, with Shift too: speed is for the drag
    return true;
}

bool Slider::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    double v = valueAt(p.x);
    const double at = value.toTravel(v);
    if (m.speed() != 1) { // ten times faster or slower, from where the value is
        if (m_speed == 1) m_fineTravel = value.toTravel(value.value());
        m_fineTravel = std::clamp(m_fineTravel + (at - m_at) * m.speed(), 0., 1.);
        v = value.fromTravel(m_fineTravel);
    } else {
        for (double snap : snaps)
            if (snap >= value.range.min && snap <= value.range.max && std::abs(at - value.toTravel(snap)) < 0.012) v = snap;
    }
    m_speed = m.speed();
    m_at = at;
    if (value.edit(v)) update();
    return true;
}

bool Slider::doubleClick(Point p, Modifiers)
{
    if (isEditing() || !editable() || !Rect{trackRect().x, m_bounds.y, trackRect().w, m_bounds.h}.contains(p)) return false;
    instant([&] { value.edit(value.defaultValue); });
    return true;
}

bool Slider::key(Key k, Modifiers m)
{
    if (k == Key::Escape) return cancel();
    if (!editable() || isEditing()) return false;
    const int dir = direction(k);
    if (!dir && k != Key::Reset) return false;
    instant([&] {
        if (k == Key::Reset)
            value.edit(value.defaultValue);
        else
            nudge(value, dir, m.speed());
    });
    return true;
}

void Slider::restore() { value.setValue(m_pressValue); }

// --- Input of the pad

XYPad::XYPad()
{
    for (Number *n : {&x, &y}) n->decimals = 3;
}

Rect XYPad::areaRect() const
{
    const Rect b = body(label);
    if (!round) return b;
    const double d = std::max(0., std::min(b.w, b.h));
    return {b.center().x - d / 2, b.center().y - d / 2, d, d};
}

bool XYPad::put(double tx, double ty)
{
    if (round) {
        const double dx = 2 * tx - 1, dy = 2 * ty - 1, far = std::hypot(dx, dy);
        if (far > 1) tx = 0.5 + dx / far / 2, ty = 0.5 + dy / far / 2;
    }
    const bool changed = x.edit(x.fromTravel(tx));
    return y.edit(y.fromTravel(ty)) || changed;
}

void XYPad::drag(Point p)
{
    const Rect a = areaRect().inset(inset);
    if (put((p.x - a.x) / std::max(1., a.w), (a.bottom() - p.y) / std::max(1., a.h))) update();
}

bool XYPad::press(Point p, Modifiers m)
{
    if (editable() && areaRect().contains(p)) land();
    if (isEditing() || !editable() || !areaRect().contains(p)) return false;
    m_pressX = x.value();
    m_pressY = y.value();
    m_body.pos = {x.toTravel(m_pressX), y.toTravel(m_pressY)};
    m_body.vel = {0, 0};
    begin(m.pointer);
    drag(p);
    return true;
}

bool XYPad::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    drag(p);
    return true;
}

bool XYPad::release(Modifiers m)
{
    if (m_flying) return false;
    if (spring && isEditing() && m.pointer == pointer()) {
        if (springs()) {
            m_body.pos = {x.toTravel(x.value()), y.toTravel(y.value())};
            m_flying = true; // tick() ends the gesture
            return true;
        }
        if (rest()) update();
    }
    return Control::release(m);
}

bool XYPad::rest()
{
    const bool changed = x.edit(x.defaultValue);
    return y.edit(y.defaultValue) || changed;
}

void XYPad::land()
{
    if (!m_flying) return;
    m_flying = false;
    end();
}

bool XYPad::resetToDefault()
{
    if (editable()) land();
    return Control::resetToDefault();
}

bool XYPad::tick(double dt)
{
    if (!isEditing() || !(dt > 0)) return false;
    dt = std::min(dt, 0.1); // a host that stalled
    const std::vector<double> now{x.toTravel(x.value()), y.toTravel(y.value())};
    if (!m_flying) {
        if (!springs()) return false;
        const double part = 1 - std::exp(-dt / 0.04); // the speed of the last moments: a hand that stopped throws nothing
        for (std::size_t i = 0; i < 2; ++i) m_body.vel[i] += part * ((now[i] - m_body.pos[i]) / dt - m_body.vel[i]);
        m_body.pos = now;
        return false;
    }
    if (!editable()) return cancel();

    core::physics::Settings s;
    s.mode = core::physics::Settings::MassSpring;
    s.tension = 120;
    s.friction = 22 - 19 * std::min(inertia, 1.); // 22: no swing at all with that tension
    m_body.target = {x.toTravel(x.defaultValue), y.toTravel(y.defaultValue)};
    bool moving = springs();
    const int steps = static_cast<int>(std::ceil(dt * 240));
    for (int i = 0; i < steps && moving; ++i) {
        moving = core::physics::step(m_body, s, dt / steps);
        const double dx = 2 * m_body.pos[0] - 1, dy = 2 * m_body.pos[1] - 1, far = std::hypot(dx, dy);
        if (round && far > 1) { // it bounces on the disc
            const double nx = dx / far, ny = dy / far, out = m_body.vel[0] * nx + m_body.vel[1] * ny;
            m_body.pos = {0.5 + nx / 2, 0.5 + ny / 2};
            if (out > 0) m_body.vel = {m_body.vel[0] - (1 + s.wall) * out * nx, m_body.vel[1] - (1 + s.wall) * out * ny};
        }
    }
    const bool changed = moving ? put(m_body.pos[0], m_body.pos[1]) : rest();
    if (changed) update();
    if (!moving) land();
    return changed;
}

bool XYPad::doubleClick(Point p, Modifiers)
{
    if (editable() && areaRect().contains(p)) land();
    if (isEditing() || !editable() || !areaRect().contains(p)) return false;
    instant([&] {
        x.edit(x.defaultValue);
        y.edit(y.defaultValue);
    });
    return true;
}

bool XYPad::key(Key k, Modifiers m)
{
    if (k == Key::Escape) return cancel();
    if (editable()) land();
    if (!editable() || isEditing()) return false;
    if (k != Key::Reset && !direction(k)) return false;
    const double step = 0.01 * m.speed(); // Shift takes larger steps on the pad, Alt+Shift smaller
    instant([&] {
        if (k == Key::Reset) {
            x.edit(x.defaultValue);
            y.edit(y.defaultValue);
            return;
        }
        Number &n = (k == Key::Left || k == Key::Right) ? x : y;
        nudgeTravel(n, direction(k), step);
        if (round) put(x.toTravel(x.value()), y.toTravel(y.value()));
    });
    return true;
}

void XYPad::restore()
{
    m_flying = false;
    x.setValue(m_pressX);
    y.setValue(m_pressY);
}

} // namespace pxs::ui
