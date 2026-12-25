#include <pxs/ui/surface.h>

#include <algorithm>
#include <cmath>

namespace pxs::ui {
namespace {

double distance(Point a, Point b) { return std::hypot(a.x - b.x, a.y - b.y); }

} // namespace

void Surface::clear()
{
    cancelAll();
    leave();
    if (m_focus) m_focus->focused = false;
    m_focus = nullptr;
    m_tap.reset();
    m_controls.clear();
}

void Surface::remove(Control &c)
{
    for (auto it = m_grips.begin(); it != m_grips.end();) {
        const auto next = std::next(it);
        if (it->second.control == &c) {
            cancel(it->first); // erases it, and the other pointers of the control with it
            it = m_grips.begin();
        } else {
            it = next;
        }
    }
    if (c.isEditing()) c.cancel(); // still on its way, let go of
    if (m_focus == &c) m_focus = nullptr;
    if (m_tap && m_tap->control == &c) m_tap.reset();
    c.hovered = c.focused = false;
    m_controls.erase(std::remove(m_controls.begin(), m_controls.end(), &c), m_controls.end());
}

Control *Surface::at(Point p) const
{
    const auto it = std::find_if(m_controls.rbegin(), m_controls.rend(), [p](const Control *c) { return c->bounds().contains(p); });
    return it == m_controls.rend() ? nullptr : *it;
}

Control *Surface::held(int pointer) const
{
    const auto it = m_grips.find(pointer);
    return it == m_grips.end() ? nullptr : it->second.control;
}

bool Surface::down(Point p, double seconds, Device device, Modifiers m)
{
    if (m_grips.count(m.pointer)) cancel(m.pointer); // its release was lost
    Control *c = at(p);
    if (m_focus) m_focus->focused = false;
    m_focus = c;
    if (!c) return false;

    if (c->enabled && c->captionRect().contains(p) && c->resetToDefault()) return true; // the caption resets
    const bool shared = std::any_of(m_grips.begin(), m_grips.end(), [c](const auto &g) { return g.second.control == c && !g.second.assist; });
    Grip grip{c, p, seconds, device};
    const bool twice = m_tap && m_tap->control == c && seconds - m_tap->seconds <= kDoubleTap &&
                       distance(m_tap->at, p) <= (device == Device::Touch ? 2 * kTouchSlop : kMouseSlop);
    m_tap.reset();
    if (!shared && c->cursor(p) == Cursor::Text) {
        grip.typing = true;
    } else if (!shared && twice && c->doubleClick(p, m)) {
        grip.spent = true;
    } else if (!c->press(p, m)) {
        if (!shared) return false;
        grip.assist = true; // a second finger resting on a control held: fine adjustment
    }
    if (std::find(m_controls.begin(), m_controls.end(), c) == m_controls.end()) { // its host took it off from its onEdit
        c->cancel();
        return true;
    }
    m_grips[m.pointer] = grip;
    return true;
}

bool Surface::secondary(Point p)
{
    Control *c = at(p);
    return c && c->resetToDefault();
}

bool Surface::move(Point p, Modifiers m)
{
    const auto it = m_grips.find(m.pointer);
    if (it == m_grips.end()) return false;
    Grip &g = it->second;
    const bool moved = g.moved;
    g.moved = g.moved || distance(g.start, p) > (g.device == Device::Touch ? kTouchSlop : kMouseSlop);
    // a drag that began on a value is no tap: what can be dragged takes it from where it began (an encoder's value is in its
    // dial). A text field cannot: it takes the press without editing, and is let go of at once
    if (g.typing && g.moved && !moved && g.control->press(g.start, m)) {
        g.typing = !g.control->isEditing();
        if (g.typing) g.control->cancel();
    }
    if (g.typing || g.spent || g.assist) return false;
    if (std::any_of(m_grips.begin(), m_grips.end(), [&g](const auto &o) { return o.second.assist && o.second.control == g.control; }))
        m.fine = m.alt = true; // a second finger resting: the slow hand
    g.control->pointerAt = p;
    return g.control->move(p, m);
}

bool Surface::up(Point p, double seconds, Modifiers m)
{
    const auto it = m_grips.find(m.pointer);
    if (it == m_grips.end()) return false;
    const Grip g = it->second;
    m_grips.erase(it);
    const bool tap = !g.moved && distance(g.start, p) <= (g.device == Device::Touch ? kTouchSlop : kMouseSlop) &&
                     seconds - g.since <= kDoubleTap;
    if (g.typing) {
        if (tap && onType) onType(*g.control);
        return true;
    }
    if (g.assist) return true;
    if (!g.spent) g.control->release(m);
    if (std::find(m_controls.begin(), m_controls.end(), g.control) == m_controls.end()) return true; // taken off meanwhile
    if (tap && !g.spent) m_tap = Tap{g.control, g.start, seconds};
    if (g.device == Device::Touch) g.control->hovered = false; // a finger gone leaves no hover
    return true;
}

void Surface::cancel(int pointer)
{
    const auto it = m_grips.find(pointer);
    if (it == m_grips.end()) return;
    const Grip g = it->second;
    m_grips.erase(it);
    if (g.assist || g.typing) return;
    g.control->cancel();
    // a control played by several pointers has let go of them all
    for (auto other = m_grips.begin(); other != m_grips.end();)
        other = other->second.control == g.control ? m_grips.erase(other) : std::next(other);
}

void Surface::cancelAll()
{
    while (!m_grips.empty()) cancel(m_grips.begin()->first);
}

void Surface::hover(Point p)
{
    Control *c = held(0) ? held(0) : at(p);
    leave();
    if (!c) return;
    c->hovered = true;
    c->pointerAt = p;
}

void Surface::leave()
{
    for (Control *c : m_controls) c->hovered = false;
}

bool Surface::wheel(Point p, double steps, Modifiers m)
{
    Control *c = at(p);
    return c && std::isfinite(steps) && c->wheel(p, steps, m);
}

Cursor Surface::cursor(Point p) const
{
    const Control *c = held(0) ? held(0) : at(p);
    return c ? c->cursor(p) : Cursor::Default;
}

void Surface::focusNext(bool backwards)
{
    if (m_controls.empty()) return;
    const auto n = static_cast<std::ptrdiff_t>(m_controls.size());
    const auto it = std::find(m_controls.begin(), m_controls.end(), m_focus);
    const std::ptrdiff_t i = it == m_controls.end() ? (backwards ? n - 1 : 0) : (it - m_controls.begin() + (backwards ? n - 1 : 1)) % n;
    if (m_focus) m_focus->focused = false;
    m_focus = m_controls[static_cast<std::size_t>(i)];
    m_focus->focused = true;
}

bool Surface::key(Key k, Modifiers m)
{
    if (!m_focus) return false;
    m_focus->focused = true;
    const bool used = m_focus->key(k, m);
    if (used && k == Key::Escape) // the gesture it ended is over for its pointers too
        for (auto it = m_grips.begin(); it != m_grips.end();)
            it = it->second.control == m_focus ? m_grips.erase(it) : std::next(it);
    return used;
}

bool Surface::tick(double seconds)
{
    bool changed = false;
    for (std::size_t i = 0; i < m_controls.size();) {
        Control *c = m_controls[i];
        changed = c->tick(seconds) || changed;
        if (i < m_controls.size() && m_controls[i] == c) ++i; // else its host took it off from its onEdit
    }
    return changed;
}

bool Surface::animating() const
{
    return std::any_of(m_controls.begin(), m_controls.end(), [](const Control *c) { return c->animating(); });
}

} // namespace pxs::ui
