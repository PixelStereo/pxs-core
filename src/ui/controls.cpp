#include <pxs/ui/controls.h>

#include <algorithm>
#include <cmath>
#include <locale>
#include <sstream>

namespace pxs::ui {

// --- Control

void Control::begin()
{
    if (m_editing) return;
    m_editing = true;
    if (onEdit) onEdit(Edit::Begin);
}

void Control::update() const
{
    if (onEdit) onEdit(Edit::Update);
}

void Control::end()
{
    if (!m_editing) return;
    m_editing = false;
    if (onEdit) onEdit(Edit::End);
}

bool Control::movable(Point p)
{
    if (!m_editing || !std::isfinite(p.x) || !std::isfinite(p.y)) return false;
    if (editable()) return true;
    cancel();
    return false;
}

bool Control::release()
{
    if (!m_editing) return false;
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
    if (onEdit) onEdit(Edit::Begin);
    n.edit(v);
    if (onEdit) onEdit(Edit::End);
    return true;
}

// --- Number

void Number::setRange(double min, double max)
{
    if (!std::isfinite(min)) min = 0;
    if (!std::isfinite(max) || max <= min) max = min + 1;
    range.min = min;
    range.max = max;
    defaultValue = std::clamp(defaultValue, min, max);
    m_value = std::clamp(m_value, min, max);
}

double Number::value() const
{
    if (binding.get) {
        const double v = binding.get();
        return std::isfinite(v) ? std::clamp(v, range.min, range.max) : range.min;
    }
    return std::clamp(m_value, range.min, range.max);
}

void Number::setValue(double v)
{
    if (!std::isfinite(v)) return;
    v = std::clamp(v, range.min, range.max);
    if (binding.set)
        binding.set(v);
    else
        m_value = v;
}

bool Number::edit(double v)
{
    if (!std::isfinite(v)) return false;
    const double q = std::pow(10., whole ? 0 : std::clamp(decimals, 0, 12));
    if (rounded || whole) v = std::round(v * q) / q;
    v = std::clamp(v, range.min, range.max);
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
    return out.str() + suffix;
}

bool Number::parse(std::string_view typed, double &out) const
{
    std::string s(typed);
    if (!suffix.empty())
        if (const auto at = s.rfind(suffix); at != std::string::npos && at + suffix.size() == s.size()) s.erase(at);
    std::replace(s.begin(), s.end(), ',', '.');
    std::istringstream in(s);
    in.imbue(std::locale::classic());
    double v = 0;
    if (!(in >> v) || !std::isfinite(v)) return false;
    if (!(in >> std::ws).eof()) return false;
    out = v;
    return true;
}

namespace {

int direction(Key k)
{
    if (k == Key::Up || k == Key::Right) return 1;
    if (k == Key::Down || k == Key::Left) return -1;
    return 0;
}

// A whole gesture in one call: a key, a reset, a typed value
template <typename Change> void once(const std::function<void(Edit)> &onEdit, Change change)
{
    if (onEdit) onEdit(Edit::Begin);
    change();
    if (onEdit) onEdit(Edit::End);
}

} // namespace

// --- Input of the knob

Rect RangeKnob::dialRect() const
{
    const double rows = hasSpread ? 2 : 1;
    const double d = std::max(0., std::min(m_bounds.w - 8, m_bounds.h - 22 - rows * 20));
    return {m_bounds.center().x - d / 2, m_bounds.y + 20, d, d};
}

Rect RangeKnob::readoutRect() const
{
    const Rect d = dialRect();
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

bool RangeKnob::press(Point p, Modifiers m)
{
    if (isEditing() || !editable() || !dialRect().contains(p)) return false;
    m_press = p;
    m_dragSpread = hasSpread && m.alt;
    m_pressValue = value.value();
    m_pressTravel = value.toTravel(m_pressValue);
    m_pressSpread = m_spread;
    begin();
    return true;
}

bool RangeKnob::move(Point p, Modifiers m)
{
    if (!movable(p)) return false;
    const double d = (m_press.y - p.y) / kPixelsForRange * (m.fine ? 0.1 : 1.);
    if (m_dragSpread ? editSpread(m_pressSpread + d) : value.edit(value.fromTravel(m_pressTravel + d))) update();
    return true;
}

bool RangeKnob::doubleClick(Point p, Modifiers m)
{
    if (isEditing() || !editable() || !dialRect().contains(p)) return false;
    once(onEdit, [&] {
        if (hasSpread && m.alt)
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
    const double step = m.fine ? 0.002 : 0.02;
    once(onEdit, [&] {
        if (k == Key::Reset)
            value.edit(value.defaultValue);
        else if (hasSpread && m.alt)
            editSpread(m_spread + dir * step);
        else if (value.whole)
            value.edit(value.value() + dir);
        else
            value.edit(value.fromTravel(value.toTravel(value.value()) + dir * step));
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

Rect Slider::trackRect() const
{
    return {m_bounds.x, m_bounds.y + m_bounds.h - 18, std::max(0., m_bounds.w - readoutRoom() - 8), 16};
}

Rect Slider::readoutRect() const
{
    const Rect t = trackRect();
    return {m_bounds.right() - readoutRoom(), t.y - 2, readoutRoom(), 20};
}

double Slider::valueAt(double x) const
{
    const Rect t = trackRect();
    const double knob = t.h / 2; // the handle stays inside the bar
    return value.fromTravel((x - t.x - knob) / std::max(1., t.w - 2 * knob));
}

bool Slider::press(Point p, Modifiers)
{
    Rect hit = trackRect();
    hit.y -= 4;
    hit.h += 8;
    if (isEditing() || !editable() || !hit.contains(p)) return false;
    m_pressValue = value.value();
    begin();
    if (value.edit(valueAt(p.x))) update(); // a jump, with Shift too: fine adjustment is for the drag
    return true;
}

bool Slider::move(Point p, Modifiers m)
{
    if (!movable(p)) return false;
    double v = valueAt(p.x);
    const double at = value.toTravel(v);
    if (m.fine) { // ten times finer, from where the value is
        const double now = value.toTravel(value.value());
        v = value.fromTravel(now + (at - now) * 0.1);
    } else {
        for (double snap : snaps)
            if (snap >= value.range.min && snap <= value.range.max && std::abs(at - value.toTravel(snap)) < 0.012) v = snap;
    }
    if (value.edit(v)) update();
    return true;
}

bool Slider::doubleClick(Point p, Modifiers)
{
    if (isEditing() || !editable() || !trackRect().contains(p)) return false;
    once(onEdit, [&] { value.edit(value.defaultValue); });
    return true;
}

bool Slider::key(Key k, Modifiers m)
{
    if (k == Key::Escape) return cancel();
    if (!editable() || isEditing()) return false;
    const int dir = direction(k);
    if (!dir && k != Key::Reset) return false;
    once(onEdit, [&] {
        if (k == Key::Reset) {
            value.edit(value.defaultValue);
            return;
        }
        const double before = value.value();
        if (value.whole)
            value.edit(before + dir);
        else if (!value.edit(value.fromTravel(value.toTravel(before) + dir * (m.fine ? 0.002 : 0.02))))
            value.edit(before + dir * std::pow(10., -value.decimals));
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
    return {m_bounds.x, m_bounds.y + 20, m_bounds.w, std::max(0., m_bounds.h - 20)};
}

void XYPad::drag(Point p)
{
    const Rect a = areaRect().inset(12);
    bool changed = x.edit(x.fromTravel((p.x - a.x) / std::max(1., a.w)));
    changed = y.edit(y.fromTravel((a.bottom() - p.y) / std::max(1., a.h))) || changed;
    if (changed) update();
}

bool XYPad::press(Point p, Modifiers)
{
    if (isEditing() || !editable() || !areaRect().contains(p)) return false;
    m_pressX = x.value();
    m_pressY = y.value();
    begin();
    drag(p);
    return true;
}

bool XYPad::move(Point p, Modifiers)
{
    if (!movable(p)) return false;
    drag(p);
    return true;
}

bool XYPad::doubleClick(Point p, Modifiers)
{
    if (isEditing() || !editable() || !areaRect().contains(p)) return false;
    once(onEdit, [&] {
        x.edit(x.defaultValue);
        y.edit(y.defaultValue);
    });
    return true;
}

bool XYPad::key(Key k, Modifiers m)
{
    if (k == Key::Escape) return cancel();
    if (!editable() || isEditing()) return false;
    if (k != Key::Reset && !direction(k)) return false;
    const double step = m.fine ? 0.1 : 0.01; // as pxs-qt: Shift takes larger steps on the pad
    once(onEdit, [&] {
        if (k == Key::Reset) {
            x.edit(x.defaultValue);
            y.edit(y.defaultValue);
            return;
        }
        Number &n = (k == Key::Left || k == Key::Right) ? x : y;
        n.edit(n.fromTravel(n.toTravel(n.value()) + direction(k) * step));
    });
    return true;
}

void XYPad::restore()
{
    x.setValue(m_pressX);
    y.setValue(m_pressY);
}

} // namespace pxs::ui
