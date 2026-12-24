// The widgets without a window: input traces in, values, gestures and drawing commands out.
#include <pxs/ui/controls.h>

#include "check.h"

#include <cmath>
#include <limits>
#include <locale>

using namespace pxs::ui;
using pxs::core::tree::DisplayScale;

namespace {

const Modifiers kFine{true, true}, kAlt{false, true};

bool near(double a, double b, double tolerance = 1e-6) { return std::abs(a - b) <= tolerance; }

// The gestures a control reports, as one letter each
std::string &record(Control &c, std::string &trace)
{
    c.onEdit = [&trace](Edit e) { trace += "BUEC"[static_cast<int>(e)]; };
    return trace;
}

RangeKnob knob()
{
    RangeKnob k;
    k.label = "Gain";
    k.value.setRange(0, 100);
    k.value.defaultValue = 25;
    k.value.setValue(50);
    k.setBounds({0, 0, 100, 140});
    return k;
}

void testKnobDrag()
{
    RangeKnob k = knob();
    std::string trace;
    record(k, trace);
    const Point c = k.dialRect().center();
    CHECK(k.press(c));
    CHECK(k.move({c.x, c.y - 15})); // a tenth of the 150 px
    CHECK(near(k.value.value(), 60));
    CHECK(k.move({c.x, c.y - 15}, kFine));
    CHECK(near(k.value.value(), 60)); // going fine moves nothing
    CHECK(k.move({c.x, c.y - 30}, kFine));
    CHECK(near(k.value.value(), 61));
    CHECK(k.move({c.x, c.y - 1000}));
    CHECK(near(k.value.value(), 100));
    CHECK(k.release());
    CHECK_EQ(trace, std::string("BUUUE"));
    CHECK(!k.move(c));
    CHECK(!k.release());
    CHECK(!k.press({1, 1})); // outside the dial
}

void testKnobCancelAndReset()
{
    RangeKnob k = knob();
    std::string trace;
    record(k, trace);
    const Point c = k.dialRect().center();
    k.press(c);
    k.move({c.x, c.y - 30});
    CHECK(k.key(Key::Escape));
    CHECK(near(k.value.value(), 50));
    CHECK(!k.isEditing());
    CHECK_EQ(trace, std::string("BUC"));
    CHECK(k.doubleClick(c));
    CHECK(near(k.value.value(), 25));
}

void testKnobSpreadSkewAndKeys()
{
    RangeKnob k = knob();
    k.hasSpread = true;
    Point c = k.dialRect().center();
    k.press(c, kAlt);
    k.move({c.x, c.y - 30});
    k.release();
    CHECK(near(k.spread(), 0.2));
    CHECK(near(k.value.value(), 50));
    k.doubleClick(c, kAlt);
    CHECK(near(k.spread(), 0));
    k.setSpread(7);
    CHECK(near(k.spread(), 1));

    k.key(Key::Up);
    CHECK(near(k.value.value(), 52));
    k.key(Key::Down, kFine);
    CHECK(near(k.value.value(), 51.8));
    k.value.whole = true;
    k.key(Key::Right);
    CHECK(near(k.value.value(), 53));

    k.value.whole = false;
    k.value.skew = 2; // half the travel is a quarter of the range
    CHECK(near(k.value.fromTravel(0.5), 25));
    CHECK(near(k.value.toTravel(25), 0.5));
}

void testExternalUpdates()
{
    RangeKnob k = knob();
    std::string trace;
    record(k, trace);
    const Point c = k.dialRect().center();
    k.value.setValue(10);
    CHECK_EQ(trace, std::string()); // never signalled
    k.press(c);
    k.move({c.x, c.y - 15});
    CHECK(near(k.value.value(), 20));
    k.value.setValue(90); // a source writes while the hand is on it
    k.move({c.x, c.y - 30});
    CHECK(near(k.value.value(), 30)); // the drag goes on from where it was pressed
    k.release();

    double held = 5;
    int writes = 0;
    k.value.binding = {[&] { return held; }, [&](double v) { held = v; ++writes; }};
    CHECK(near(k.value.value(), 5));
    held = 70;
    CHECK(near(k.value.value(), 70)); // no copy of its own
    CHECK_EQ(writes, 0);
    k.key(Key::Up);
    CHECK_EQ(writes, 1);
    CHECK(near(held, 72));
}

void testDisabledAndReadOnly()
{
    for (int which = 0; which < 2; ++which) {
        RangeKnob k = knob();
        std::string trace;
        record(k, trace);
        (which ? k.readOnly : k.enabled) = which != 0;
        const Point c = k.dialRect().center();
        CHECK(!k.press(c));
        CHECK(!k.doubleClick(c));
        CHECK(!k.key(Key::Up));
        CHECK(!k.commitText("3"));
        CHECK(near(k.value.value(), 50));
        CHECK_EQ(trace, std::string());
    }
}

void testText()
{
    RangeKnob k = knob();
    k.value.suffix = " Hz";
    CHECK_EQ(k.value.text(), std::string("50.00 Hz"));
    CHECK(k.commitText("12,5 Hz"));
    CHECK(near(k.value.value(), 12.5));
    CHECK(k.commitText(" 500"));
    CHECK(near(k.value.value(), 100));
    for (const char *bad : {"", "Hz", "abc", "1x", "nan", "inf"}) CHECK(!k.commitText(bad));
    CHECK(near(k.value.value(), 100));
    k.value.setRange(-1, 1);
    k.value.setValue(-0.0001);
    CHECK_EQ(k.value.text(), std::string("0.00 Hz"));
}

void testInvalidNumbers()
{
    const double inf = std::numeric_limits<double>::infinity(), nan = std::numeric_limits<double>::quiet_NaN();
    Number n;
    n.setRange(5, 5);
    CHECK(near(n.range.max, 6));
    n.setRange(nan, inf);
    CHECK(near(n.range.min, 0));
    CHECK(near(n.range.max, 1));
    n.setValue(0.5);
    n.setValue(nan);
    n.setValue(inf);
    CHECK(!n.edit(nan));
    CHECK(near(n.value(), 0.5));
    n.binding.get = [nan] { return nan; };
    CHECK(near(n.value(), 0));
}

void testSlider()
{
    Slider s;
    s.value.setRange(0, 100);
    s.value.decimals = 0;
    s.value.defaultValue = 10;
    s.snaps = {50};
    s.setBounds({0, 0, 296, 36}); // a bar 216 wide: 200 px of travel
    std::string trace;
    record(s, trace);
    const Rect t = s.trackRect();
    const auto at = [&](double travel) { return Point{t.x + t.h / 2 + travel * (t.w - t.h), t.center().y}; };
    CHECK(s.press(at(0.25))); // a press jumps
    CHECK(near(s.value.value(), 25));
    s.move(at(0.495)); // caught by the snap
    CHECK(near(s.value.value(), 50));
    s.move(at(0.6));
    CHECK(near(s.value.value(), 60));
    s.move(at(1.0), kFine);
    CHECK(near(s.value.value(), 64));
    s.move(at(5));
    CHECK(near(s.value.value(), 100));
    CHECK(s.cancel());
    CHECK(near(s.value.value(), 0)); // as before the gesture
    CHECK_EQ(trace.back(), 'C');
    CHECK(s.doubleClick(at(0.5)));
    CHECK(near(s.value.value(), 10));
    CHECK(s.press(at(0.9), kFine)); // Shift jumps too
    CHECK(near(s.value.value(), 90));
    s.release();
    CHECK(!s.press({t.right() + 20, t.y})); // the readout is not the bar

    s.value.setValue(1);
    s.key(Key::Down, kFine); // a step too small to show still moves
    CHECK(near(s.value.value(), 0));

    s.value.setRange(20, 20000);
    s.value.range.scale = DisplayScale::Logarithmic;
    s.snaps.clear();
    s.press(at(0.5));
    s.release();
    CHECK(near(s.value.value(), std::round(std::sqrt(20. * 20000.))));
}

void testPad()
{
    XYPad p;
    p.label = "Position";
    p.setBounds({0, 0, 224, 244}); // 200 px of travel on each axis
    std::string trace;
    record(p, trace);
    CHECK(p.press({62, 182}));
    CHECK(near(p.x.value(), 0.25));
    CHECK(near(p.y.value(), 0.25)); // y upwards
    p.move({1000, -1000});
    CHECK(near(p.x.value(), 1));
    CHECK(near(p.y.value(), 1));
    p.release();
    CHECK_EQ(trace, std::string("BUUE"));
    p.key(Key::Left);
    p.key(Key::Down, Modifiers{true, false});
    CHECK(near(p.x.value(), 0.99));
    CHECK(near(p.y.value(), 0.9));
    p.press({12, 232});
    p.cancel();
    CHECK(near(p.x.value(), 0.99));
    CHECK(near(p.y.value(), 0.9));
    p.key(Key::Reset);
    CHECK(near(p.x.value(), 0));
    CHECK(!p.press({10, 5})); // the caption
}

void testGestureSafety()
{
    RangeKnob k = knob();
    std::string trace;
    record(k, trace);
    const Point c = k.dialRect().center();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    k.press(c);
    k.move({c.x, c.y - 15});
    CHECK(!k.press(c)); // a second press does not restart the gesture
    CHECK(!k.doubleClick(c));
    CHECK(!k.move({nan, nan}));
    CHECK(near(k.value.value(), 60));
    k.cancel();
    CHECK(near(k.value.value(), 50));
    k.press(c);
    k.move({c.x, c.y - 15});
    k.enabled = false; // disabled under the hand
    CHECK(!k.move({c.x, c.y - 30}));
    CHECK(!k.isEditing());
    CHECK(near(k.value.value(), 50));
    CHECK_EQ(trace, std::string("BUCBUC"));
}

void testHostHints()
{
    RangeKnob k = knob();
    Slider s;
    s.setBounds({0, 0, 260, 36});
    XYPad p;
    p.setBounds({0, 0, 200, 220});
    CHECK(k.cursor(k.dialRect().center()) == Cursor::Vertical);
    CHECK(k.cursor(k.textRect().center()) == Cursor::Text);
    CHECK(k.cursor({1, 1}) == Cursor::Default);
    CHECK(s.cursor(s.trackRect().center()) == Cursor::Horizontal);
    CHECK(s.cursor(s.textRect().center()) == Cursor::Text);
    CHECK(p.cursor({100, 100}) == Cursor::Cross);
    CHECK(p.textRect().w == 0);
    CHECK(!p.commitText("1"));
    Control &any = s;
    CHECK(any.commitText("0.5"));
    CHECK(near(s.value.value(), 0.5));
    k.press(k.dialRect().center());
    CHECK(k.cursor({-50, -50}) == Cursor::Vertical); // the drag keeps its pointer
    CHECK(!k.commitText("3"));                       // no text in the middle of a gesture
    k.release();
    k.readOnly = true;
    CHECK(k.cursor(k.dialRect().center()) == Cursor::Default);
}

// The mark the host asks for, whatever the locale
void testDecimalSeparator()
{
    Number n;
    n.setRange(0, 10);
    n.suffix = " s";
    n.setValue(2.5);
    setDecimalSeparator(',');
    CHECK(n.text() == "2,50 s");
    double typed = 0;
    CHECK(n.parse("3,5 s", typed) && typed == 3.5);
    CHECK(n.parse("3.5", typed) && typed == 3.5);
    CHECK(n.parse("4s", typed) && typed == 4); // the unit as people type it
    CHECK(n.parse(" 4.5 s ", typed) && typed == 4.5);
    CHECK(!n.parse("5 ms", typed) && !n.parse("s", typed) && typed == 4.5); // another unit, no number
    setDecimalSeparator(';'); // no mark: the point
    CHECK(n.text() == "2.50 s");
}

// A host in a locale with a decimal comma
void testLocale()
{
    struct Comma : std::numpunct<char> {
        char do_decimal_point() const override { return ','; }
        std::string do_grouping() const override { return "\3"; }
    };
    const std::locale before = std::locale::global(std::locale(std::locale::classic(), new Comma));
    Number n;
    n.setRange(0, 10000);
    n.setValue(1234.5);
    CHECK_EQ(n.text(), std::string("1234.50"));
    double v = 0;
    CHECK(n.parse("12.5", v));
    CHECK(near(v, 12.5));
    std::locale::global(before);
}

// Several pointers, no caption, a step
void testPointersAndStep()
{
    Slider s;
    s.value.setRange(0, 10);
    s.value.setStep(0.5);
    CHECK_EQ(s.value.decimals, 1);
    s.setBounds({0, 0, 296, 36});
    const Rect t = s.trackRect();
    CHECK(s.press({t.x + t.w * 0.33, t.center().y}, {false, false, 3}));
    CHECK(near(std::fmod(s.value.value(), 0.5), 0));
    const double held = s.value.value();
    CHECK(!s.move({t.right(), t.center().y}, {false, false, 4})); // another finger
    CHECK(!s.release({false, false, 4}));
    CHECK(near(s.value.value(), held));
    CHECK(s.release({false, false, 3}));

    RangeKnob k;
    k.setBounds({0, 0, 100, 100});
    CHECK(near(k.dialRect().center().x, 50));
    CHECK(k.dialRect().y < 10); // no caption, no room kept for it
    k.valueInside = true;
    CHECK(near(k.dialRect().center().y, 50));
    CHECK(k.dialRect().contains(k.readoutRect().center()));
}

// Every command of every state is finite, and a control too small to draw draws nothing
void testPaint()
{
    RangeKnob k = knob();
    k.hasSpread = true;
    k.setSpread(0.2);
    k.value.setRange(-50, 50);
    k.focused = true;
    Slider s;
    s.label = "Level";
    s.ticks = 4;
    s.origin = 0.5;
    s.setBounds({0, 0, 260, 36});
    XYPad p;
    p.setBounds({0, 0, 200, 220});
    for (const Theme &theme : {graphite(), porcelain()}) {
        for (bool enabled : {true, false}) {
            for (Control *c : {static_cast<Control *>(&k), static_cast<Control *>(&s), static_cast<Control *>(&p)}) {
                c->enabled = enabled;
                DrawList list;
                c->paint(theme, list);
                CHECK(!list.commands().empty());
                for (const Command &cmd : list.commands())
                    for (double v : {cmd.rect.x, cmd.rect.y, cmd.rect.w, cmd.rect.h, cmd.center.x, cmd.center.y, cmd.from.x, cmd.from.y,
                                     cmd.to.x, cmd.to.y, cmd.radius, cmd.width, cmd.start, cmd.sweep, cmd.size})
                        CHECK(std::isfinite(v));
                const Rect before = c->bounds();
                c->setBounds({0, 0, 4, 4});
                DrawList nothing;
                c->paint(theme, nothing);
                CHECK(nothing.commands().empty());
                c->setBounds(before);
            }
        }
    }
}

// A number too long for its place is still the whole number
void testValuesAreNeverCut()
{
    Slider s;
    s.value.setRange(0, 1e9);
    s.value.setValue(123456789);
    s.setBounds({0, 0, 160, 36});
    DrawList list;
    s.paint(graphite(), list);
    bool found = false;
    for (const Command &c : list.commands())
        if (c.text == s.value.text()) found = c.whole;
    CHECK(found);
}

// A step wider than what an arrow moves by: the arrow takes one step, it is not rounded back to where it was
void testArrowsOnACoarseStep()
{
    RangeKnob k;
    k.setBounds({0, 0, 100, 120});
    Slider s;
    s.setBounds({0, 0, 200, 30});
    XYPad p;
    p.setBounds({0, 0, 200, 200});
    for (Number *n : {&k.value, &s.value, &p.x, &p.y}) {
        n->setRange(0, 100);
        n->setStep(10);
        n->setValue(50);
    }
    k.key(Key::Up);
    s.key(Key::Up);
    p.key(Key::Right);
    p.key(Key::Down);
    CHECK_EQ(k.value.value(), 60.0);
    CHECK_EQ(s.value.value(), 60.0);
    CHECK_EQ(p.x.value(), 60.0);
    CHECK_EQ(p.y.value(), 40.0);

    // whole numbers on a coarse step too
    k.value.whole = s.value.whole = true;
    k.key(Key::Down);
    s.key(Key::Down);
    CHECK_EQ(k.value.value(), 50.0);
    CHECK_EQ(s.value.value(), 50.0);
}

} // namespace

// A bar over the whole bounds: its ends are the range's, and past them the number is only typed
void testBar()
{
    Slider s;
    s.style = Slider::Style::Bar;
    s.label = "not drawn, and no row to click";
    s.value.setRange(0, 100);
    s.value.setLimits(-50, 400);
    s.value.decimals = 1;
    s.setBounds({10, 0, 200, 18});
    CHECK(s.trackRect().w == 200 && s.captionRect().w == 0 && s.textRect().w == 0);
    CHECK(s.press({10, 9}));
    CHECK_EQ(s.value.value(), 0.);
    CHECK(s.move({110, 9}));
    CHECK_EQ(s.value.value(), 50.);
    s.move({900, 9});
    CHECK_EQ(s.value.value(), 100.);
    s.release();
    CHECK(s.commitText("250"));
    CHECK_EQ(s.value.value(), 250.);
    CHECK_EQ(s.value.toTravel(s.value.value()), 1.);
    s.commitText("1000");
    CHECK_EQ(s.value.value(), 400.);
    s.value.setValue(-80);
    CHECK_EQ(s.value.value(), -50.);
    s.value.setLimits(0, std::nan(""));
    CHECK_EQ(s.value.value(), -50.);
    s.value.setRange(0, 100); // a new range has no other limits
    CHECK_EQ(s.value.value(), 0.);
    CHECK(!s.value.edit(-5));

    const auto fills = [&s] {
        DrawList out;
        s.paint(graphite(), out);
        for (const Command &c : out.commands()) CHECK(c.kind != Command::Kind::Text && c.kind != Command::Kind::FillCircle);
        return out.commands();
    };
    s.value.setRange(-100, 100);
    s.value.setValue(-50); // filled from its origin, towards the left
    const auto filled = fills()[2];
    CHECK(filled.rect.x == 60 && filled.rect.w == 50);
    s.gradient = {{0, Color::rgb(0x000000)}, {1, Color::rgb(0xffffff)}};
    CHECK(fills()[0].paint.stops.size() == 2);
}

int main()
{
    testKnobDrag();
    testKnobCancelAndReset();
    testKnobSpreadSkewAndKeys();
    testExternalUpdates();
    testDisabledAndReadOnly();
    testText();
    testInvalidNumbers();
    testSlider();
    testPad();
    testGestureSafety();
    testDecimalSeparator();
    testLocale();
    testHostHints();
    testPointersAndStep();
    testPaint();
    testValuesAreNeverCut();
    testArrowsOnACoarseStep();
    testBar();
    return pxs_test::finish("ui");
}
