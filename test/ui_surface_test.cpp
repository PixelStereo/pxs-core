// The same widgets under a mouse, under fingers and under a keyboard, through the surface a host feeds.
#include <pxs/ui/choices.h>
#include <pxs/ui/color.h>
#include <pxs/ui/multi.h>
#include <pxs/ui/surface.h>
#include <pxs/ui/values.h>

#include "check.h"

#include <cmath>

using namespace pxs::ui;
using Device = Surface::Device;

namespace {

bool near(double a, double b, double tolerance = 1e-6) { return std::abs(a - b) <= tolerance; }
Modifiers finger(int n) { return {false, false, n}; }

void tap(Surface &s, Point p, double at, Device d = Device::Touch)
{
    s.down(p, at, d, finger(1));
    s.up(p, at + 0.05, finger(1));
}

// Every widget a hand sets answers a finger, and a mouse says that it can be taken
void testEveryWidgetTakesAFinger()
{
    Fader fader;
    Stepper stepper;
    Toggle toggle;
    ChoiceButtons buttons;
    buttons.choices = {"a", "b"};
    buttons.value.setRange(0, 1);
    ChoiceMenu menu;
    menu.choices = {"a"};
    PushButton push;
    TextBox text;
    PointsPad points;
    points.balls.resize(1);
    MultiSlider multi;
    multi.values.assign(4, 0);
    AdsrEditor adsr;
    CurveEditor curve;
    ColorSwatch swatch;
    ColorPicker picker;
    XYPad pad;
    Slider slider;
    RangeKnob knob;

    const Rect box{0, 0, 200, 200};
    struct Case {
        Control *control;
        Point touch;
    };
    stepper.setBounds(box);
    adsr.setBounds(box);
    curve.setBounds(box);
    knob.setBounds(box);
    slider.setBounds({0, 0, 200, 44});
    const Case cases[] = {{&fader, {50, 50}},           {&stepper, stepper.plusRect().center()}, {&toggle, {50, 50}},
                          {&buttons, {150, 20}},        {&menu, {50, 50}},                       {&push, {50, 50}},
                          {&text, {50, 50}},            {&points, {50, 50}},                     {&multi, {60, 60}},
                          {&adsr, adsr.handles()[2]},   {&curve, {100, 60}},                     {&swatch, {50, 50}},
                          {&picker, {50, 50}},          {&pad, {50, 50}},                        {&slider, {80, 3}},
                          {&knob, knob.dialRect().center()}};
    for (const Case &c : cases) {
        if (c.control != &slider) c.control->setBounds(box);
        Surface s;
        s.add(*c.control);
        CHECK(s.cursor(c.touch) != Cursor::Default);
        CHECK(s.down(c.touch, 1, Device::Touch, finger(1)));
        CHECK(s.up(c.touch, 1.05, finger(1)));
        CHECK(!c.control->isEditing() || c.control == static_cast<Control *>(&push));
        c.control->enabled = false;
        CHECK(!s.down(c.touch, 3, Device::Touch, finger(1)));
        CHECK(s.cursor(c.touch) == Cursor::Default);
        s.up(c.touch, 3.05, finger(1));
    }
}

void testDoubleTap()
{
    Fader f;
    f.value.setRange(0, 100);
    f.value.defaultValue = 30;
    f.setBounds({0, 0, 200, 40});
    Surface s;
    s.add(f);
    tap(s, {150, 20}, 1);
    CHECK(near(f.value.value(), 75));
    tap(s, {154, 22}, 1.2); // a finger is not exact
    CHECK(near(f.value.value(), 30));
    tap(s, {150, 20}, 1.4); // a third tap is a first one again
    CHECK(near(f.value.value(), 75));
    tap(s, {150, 20}, 3);
    CHECK(near(f.value.value(), 75)); // too late to be double
    tap(s, {20, 20}, 3.1);
    CHECK(near(f.value.value(), 10)); // too far
    // a drag is no tap
    s.down({100, 20}, 5, Device::Mouse, finger(0));
    s.move({140, 20}, finger(0));
    s.up({100, 20}, 5.1, finger(0));
    tap(s, {100, 20}, 5.2, Device::Mouse);
    CHECK(near(f.value.value(), 50));
}

void testTyping()
{
    Slider v;
    v.value.setRange(0, 100);
    v.setBounds({0, 0, 300, 44});
    Surface s;
    s.add(v);
    int asked = 0;
    s.onType = [&](Control &c) { asked += &c == &v; };
    const Point p = v.readoutRect().center();
    CHECK(s.cursor(p) == Cursor::Text);
    tap(s, p, 1);
    CHECK_EQ(asked, 1);
    s.down(p, 2, Device::Touch, finger(1));
    s.move({p.x, p.y + 80}, finger(1)); // a finger sliding away types nothing
    s.up(p, 2.1, finger(1));
    CHECK_EQ(asked, 1);
}

// An encoder's value is written in its dial: a tap there types it, a drag there turns it
void testDragFromAValue()
{
    Surface s;
    RangeKnob k;
    k.valueInside = true;
    k.value.setRange(0, 100);
    k.setBounds({0, 0, 120, 120});
    s.add(k);
    int asked = 0;
    s.onType = [&](Control &) { ++asked; };
    const Point c = k.dialRect().center();
    CHECK(s.cursor(c) == Cursor::Text);
    CHECK(s.down(c, 1, Device::Touch, finger(1)));
    CHECK(s.move({c.x, c.y - 75}, finger(1)));
    CHECK(s.up({c.x, c.y - 75}, 1.5, finger(1)));
    CHECK(near(k.value.value(), 50));
    CHECK_EQ(asked, 0);
    tap(s, c, 3);
    CHECK_EQ(asked, 1);
    CHECK(near(k.value.value(), 50));
}

void testNoDragOnATextField()
{
    Surface s;
    TextBox t;
    t.setBounds({0, 0, 200, 60});
    int typed = 0, asked = 0;
    s.onType = [&](Control &) { ++typed; };
    t.onRequest = [&](Request) { ++asked; };
    s.add(t);
    CHECK(s.down({40, 30}, 1, Device::Touch, finger(1)));
    CHECK(!s.move({70, 30}, finger(1)));
    CHECK(!s.move({80, 30}, finger(1)));
    CHECK(s.up({80, 30}, 1.2, finger(1)));
    CHECK_EQ(typed, 0);
    CHECK_EQ(asked, 0);
    tap(s, {40, 30}, 3);
    CHECK_EQ(typed, 1);
    CHECK_EQ(asked, 0);
}

void testFineFinger()
{
    RangeKnob k;
    k.value.setRange(0, 100);
    k.value.setValue(50);
    k.setBounds({0, 0, 100, 120});
    Surface s;
    s.add(k);
    const Point c = k.dialRect().center();
    s.down(c, 1, Device::Touch, finger(1));
    s.move({c.x, c.y - 15}, finger(1));
    CHECK(near(k.value.value(), 60));
    CHECK(s.down({c.x + 10, c.y}, 1.1, Device::Touch, finger(2)));
    s.move({c.x, c.y - 30}, finger(1));
    CHECK(near(k.value.value(), 61));
    s.up({c.x + 10, c.y}, 1.2, finger(2));
    CHECK(k.isEditing()); // the second finger held nothing
    s.move({c.x, c.y - 45}, finger(1));
    CHECK(near(k.value.value(), 71));
    s.up(c, 2, finger(1));
    CHECK(!k.isEditing());

    Slider v;
    v.value.setRange(0, 100);
    v.value.decimals = 2;
    v.setBounds({0, 0, 280, 44}); // readout 72, track 200: 184 of travel
    s.clear();
    s.add(v);
    const Rect t = v.trackRect();
    s.down({t.x + 8, 30}, 3, Device::Mouse, finger(0));
    s.move({t.x + 8 + 92, 30}, {true, true, 0});
    CHECK(near(v.value.value(), 5, 0.1)); // half the bar, ten times finer
    s.move({t.x + 8 + 92, 30}, {true, true, 0});
    CHECK(near(v.value.value(), 5, 0.1)); // and it stays where the hand rests
    s.up({t.x + 100, 30}, 4, finger(0));
}

void testSpreadAndWheel()
{
    RangeKnob k;
    k.value.setRange(0, 100);
    k.value.setValue(50);
    k.hasSpread = true;
    k.setBounds({0, 0, 120, 160});
    Surface s;
    s.add(k);
    const Point row = k.spreadRect().center(); // without Alt: a finger has none
    CHECK(s.cursor(row) == Cursor::Vertical);
    s.down(row, 1, Device::Touch, finger(1));
    s.move({row.x, row.y - 30}, finger(1));
    s.up(row, 2, finger(1));
    CHECK(k.spread() > 0.1);
    CHECK(near(k.value.value(), 50));
    CHECK(s.wheel(k.dialRect().center(), 1, {}));
    CHECK(near(k.value.value(), 52));
    s.wheel(k.dialRect().center(), -0.5, {}); // a trackpad: fractions add up
    CHECK(near(k.value.value(), 52));
    s.wheel(k.dialRect().center(), -0.5, {});
    CHECK(near(k.value.value(), 50));
    k.readOnly = true;
    CHECK(!s.wheel(k.dialRect().center(), 1, {}));

    Stepper st;
    st.value.setRange(0, 10);
    st.value.setStep(1);
    st.setBounds({0, 0, 200, 46});
    MultiSlider m;
    m.values.assign(4, 0.5);
    m.setBounds({0, 100, 409, 100});
    ColorPicker picker;
    picker.setValue({1, 0, 0});
    picker.setBounds({0, 250, 200, 200});
    s.clear();
    s.add(st);
    s.add(m);
    s.add(picker);
    s.wheel({100, 20}, 2, {});
    CHECK(near(st.value.value(), 2));
    s.wheel({250, 150}, 1, {});
    CHECK(near(m.values[2], 0.52) && near(m.values[0], 0.5));
    CHECK(s.wheel(picker.hueRect().center(), 1, {}));
    CHECK(near(picker.hsv().h, 0.02));
}

void testHoverFocusCancel()
{
    Toggle a;
    a.value.setRange(0, 1);
    a.setBounds({0, 0, 100, 40});
    Fader b;
    b.setBounds({0, 50, 100, 40});
    Surface s;
    s.add(a);
    s.add(b);
    s.hover({10, 10});
    CHECK(a.hovered && !b.hovered);
    tap(s, {10, 10}, 1);
    CHECK(!a.hovered); // a finger leaves no hover behind
    CHECK(!a.focused); // nor a ring: that is the keyboard's
    CHECK(s.key(Key::Activate));
    CHECK(a.focused && !a.on());
    s.focusNext();
    CHECK(b.focused && !a.focused);
    s.down({50, 70}, 2, Device::Mouse, finger(0));
    CHECK(!b.focused);
    CHECK(b.isEditing());
    s.cancelAll();
    CHECK(!b.isEditing());
    CHECK(near(b.value.value(), 0));
    CHECK(!s.move({80, 70}, finger(0)));
    s.leave();
    CHECK(!b.hovered);

    PointsPad p;
    p.balls.resize(2);
    p.setBounds({0, 100, 100, 100});
    s.add(p);
    s.down({20, 150}, 3, Device::Touch, finger(1));
    s.down({80, 150}, 3, Device::Touch, finger(2));
    CHECK(p.held(0) && p.held(1));
    s.cancel(1);
    CHECK(!p.held(0) && !p.held(1));
    CHECK(!s.up({80, 150}, 3.1, finger(2)));
}

void testRemove()
{
    Toggle a, b;
    a.setBounds({0, 0, 100, 40});
    b.setBounds({0, 50, 100, 40});
    Surface s;
    s.add(a);
    s.add(b);
    s.down({10, 10}, 0, Surface::Device::Mouse);
    s.remove(a);
    CHECK(!a.isEditing() && s.focus() == nullptr && s.at({10, 10}) == nullptr);
    CHECK(!s.up({10, 10}, 0.1));
    CHECK(s.at({10, 60}) == &b);
}

// A host that takes a control off the surface from its onEdit: the surface keeps no hold on it
void testRemovedWhilePressed()
{
    Surface s;
    Slider c;
    c.setBounds({0, 0, 200, 30});
    s.add(c);
    c.onEdit = [&](Edit e) {
        if (e == Edit::Begin) s.remove(c);
    };
    s.down({100, 15}, 0, Surface::Device::Mouse);
    CHECK(!s.move({150, 15}));
    CHECK(!s.up({150, 15}, 0.1));
    CHECK(s.focus() == nullptr);
    CHECK(!c.isEditing());

    // or while time moves: a tap that ends
    PushButton one, two;
    for (PushButton *b : {&one, &two}) {
        b->tap = true;
        b->setBounds({b == &one ? 0. : 50., 0, 40, 40});
        b->onEdit = [&s, b](Edit e) {
            if (e == Edit::End) s.remove(*b);
        };
        s.add(*b);
        s.down(b->bounds().center(), 0, Surface::Device::Mouse);
        s.up(b->bounds().center(), 0.01);
    }
    for (int i = 0; i < 2; ++i) s.tick(1);
    CHECK(!one.down() && !two.down());
    CHECK(s.at(one.bounds().center()) == nullptr && s.at(two.bounds().center()) == nullptr);
}

} // namespace

int main()
{
    testRemove();
    testEveryWidgetTakesAFinger();
    testDoubleTap();
    testTyping();
    testDragFromAValue();
    testNoDragOnATextField();
    testFineFinger();
    testSpreadAndWheel();
    testHoverFocusCancel();
    testRemovedWhilePressed();
    return pxs_test::finish("ui_surface");
}
