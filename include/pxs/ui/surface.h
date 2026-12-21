#pragma once
// What a mouse, fingers and a keyboard do to a set of controls, the same for every host: which control a pointer is on and
// keeps, the double tap (a touch screen has no double click), a tap on a value to type it, a second finger for fine
// adjustment, hover, the wheel and the keyboard's focus. A pointer is told apart by Modifiers::pointer.
#include <pxs/ui/controls.h>

#include <map>
#include <optional>
#include <vector>

namespace pxs::ui {

class Surface
{
public:
    enum class Device { Mouse, Touch };
    static constexpr double kDoubleTap = 0.35;              // seconds between two taps
    static constexpr double kMouseSlop = 5, kTouchSlop = 12; // a pointer that moves less has not moved

    std::function<void(Control &)> onType; // a value was tapped (not dragged): the host opens its text entry on textRect()

    // The controls, the last one above the others. They stay the caller's.
    void add(Control &c) { m_controls.push_back(&c); }
    void clear(); // what was held is undone
    void remove(Control &c); // before it is destroyed: what was held on it is undone, its focus and last tap forgotten
    Control *at(Point p) const;

    bool down(Point p, double seconds, Device device, Modifiers m = {});
    bool secondary(Point p); // a right click: the control under it goes back to its default
    bool move(Point p, Modifiers m = {});
    bool up(Point p, double seconds, Modifiers m = {});
    void cancel(int pointer); // a lost pointer: its gesture is undone
    void cancelAll();

    void hover(Point p); // a mouse or a pen over the surface
    void leave();
    bool wheel(Point p, double steps, Modifiers m = {}); // steps: notches, positive is more
    Cursor cursor(Point p) const;

    // The ring shows only once the keyboard is used; a pointer hides it
    Control *focus() const { return m_focus; }
    void focusNext(bool backwards = false);
    bool key(Key k, Modifiers m = {});

    bool tick(double seconds);
    bool animating() const;

private:
    struct Grip {
        Control *control = nullptr;
        Point start;
        double since = 0;
        Device device = Device::Mouse;
        bool typing = false, spent = false, assist = false, moved = false;
    };
    struct Tap {
        Control *control = nullptr;
        Point at;
        double seconds = 0;
    };
    Control *held(int pointer) const;
    std::vector<Control *> m_controls;
    std::map<int, Grip> m_grips;
    std::optional<Tap> m_tap;
    Control *m_focus = nullptr;
};

} // namespace pxs::ui
