// The widgets of OSCQontrol's pages, without a window.
#include <pxs/ui/choices.h>
#include <pxs/ui/color.h>
#include <pxs/ui/multi.h>
#include <pxs/ui/play.h>
#include <pxs/ui/surface.h>
#include <pxs/ui/values.h>

#include "check.h"

#include <cmath>
#include <vector>

using namespace pxs::ui;

namespace {

bool near(double a, double b, double tolerance = 1e-6) { return std::abs(a - b) <= tolerance; }

std::string &record(Control &c, std::string &trace)
{
    c.onEdit = [&trace](Edit e) { trace += "BUEC"[static_cast<int>(e)]; };
    return trace;
}

// Its drawing has finite numbers, and clips that close
void checkPaint(const Control &c)
{
    DrawList list;
    c.paint(graphite(), list);
    CHECK(!list.commands().empty());
    int clips = 0;
    for (const Command &cmd : list.commands()) {
        clips += cmd.kind == Command::Kind::ClipPush ? 1 : cmd.kind == Command::Kind::ClipPop ? -1 : 0;
        CHECK(clips >= 0);
        for (double v : {cmd.rect.x, cmd.rect.y, cmd.rect.w, cmd.rect.h, cmd.center.x, cmd.center.y, cmd.radius, cmd.width})
            CHECK(std::isfinite(v));
        for (const Point &p : cmd.points) CHECK(std::isfinite(p.x) && std::isfinite(p.y));
    }
    CHECK_EQ(clips, 0);
}

void testFader()
{
    Fader f;
    f.value.setRange(0, 100);
    f.value.setStep(1);
    f.value.defaultValue = 20;
    f.setBounds({0, 0, 200, 40});
    std::string trace;
    record(f, trace);
    int ticks = 0;
    f.onHaptic = [&](Haptic) { ++ticks; };
    CHECK(f.press({50, 20}));
    CHECK(near(f.value.value(), 25));
    f.move({500, 20});
    f.move({600, 20});
    CHECK(near(f.value.value(), 100));
    CHECK_EQ(ticks, 1); // once on reaching the end
    f.release();
    CHECK_EQ(trace, std::string("BUUE"));
    f.doubleClick({50, 20});
    CHECK(near(f.value.value(), 20));
    f.vertical = true;
    f.setBounds({0, 0, 40, 200});
    f.press({20, 50});
    CHECK(near(f.value.value(), 75));
    f.cancel();
    CHECK(near(f.value.value(), 20));
    f.style = Fader::Style::Slim;
    f.press({20, 200 - Fader::kSlimInset});
    CHECK(near(f.value.value(), 0));
    f.release();
    checkPaint(f);
    f.showValue = true;
    f.style = Fader::Style::Slab;
    checkPaint(f);
}

void testStepper()
{
    Stepper s;
    s.value.setRange(0, 10);
    s.value.setStep(0.5);
    s.value.setValue(5);
    s.setBounds({0, 0, 200, 46});
    std::string trace;
    record(s, trace);
    CHECK(s.press(s.plusRect().center()));
    CHECK(near(s.value.value(), 5.5));
    CHECK(s.animating());
    s.tick(0.2);
    s.tick(0.2);
    CHECK(near(s.value.value(), 5.5)); // still waiting
    s.tick(0.1);                       // 0.5 s: past 0.42 + 0.07
    CHECK(near(s.value.value(), 6));
    s.tick(0.07);
    CHECK(near(s.value.value(), 6.5));
    s.tick(100); // a stalled host
    CHECK(s.value.value() <= 8.5);
    s.release();
    CHECK(!s.animating());
    CHECK(!s.tick(1));
    CHECK_EQ(trace.front(), 'B');
    CHECK_EQ(trace.back(), 'E');
    s.press(s.minusRect().center());
    s.cancel();
    s.key(Key::Down);
    CHECK(s.commitText("2,5"));
    CHECK(near(s.value.value(), 2.5));
    CHECK(s.cursor(s.textRect().center()) == Cursor::Text);
    checkPaint(s);
}

void testViews()
{
    Meter m;
    m.value.setRange(0, 1);
    m.setBounds({0, 0, 40, 100});
    m.value.setValue(0.8);
    CHECK(m.tick(0.016));
    m.value.setValue(0.1);
    m.tick(0.25);
    m.tick(0.25);
    CHECK(near(m.peak(), 0.5)); // 0.6 a second
    for (int i = 0; i < 20; ++i) m.tick(0.1);
    CHECK(near(m.peak(), 0.1));
    CHECK(!m.press({20, 50})); // a view sets nothing
    checkPaint(m);

    Graph g;
    g.setBounds({0, 0, 240, 80});
    for (int i = 0; i < 300; ++i) {
        g.value.setValue(i % 2);
        g.tick(0.1);
    }
    CHECK_EQ(g.history().size(), Graph::kSamples);
    checkPaint(g);

    Led l;
    l.setBounds({0, 0, 40, 40});
    CHECK(!l.lit());
    l.flash();
    CHECK(l.lit());
    CHECK(l.animating());
    CHECK(!l.tick(0.1));
    CHECK(l.tick(0.1));
    CHECK(!l.lit());
    l.value.setValue(1);
    CHECK(l.lit());
    checkPaint(l);

    Section s;
    s.label = "mix";
    s.setBounds({0, 0, 200, 24});
    checkPaint(s);

    Readout r;
    r.setBounds({0, 0, 120, 50});
    r.text = "Sine";
    checkPaint(r);
}

void testToggleAndChoices()
{
    Toggle t;
    t.value.setRange(0, 1);
    t.setBounds({0, 0, 160, 44});
    std::string trace;
    record(t, trace);
    CHECK(t.press({80, 20}));
    CHECK(t.on());
    CHECK(t.press({80, 20}));
    CHECK(!t.on());
    CHECK_EQ(trace, std::string("BUEBUE"));
    checkPaint(t);

    ChoiceButtons c;
    c.choices = {"A", "B", "C", "D", "E"};
    c.value.setRange(0, 4);
    c.setBounds({0, 0, 300, 44}); // 60 each: one row
    CHECK(near(c.rects()[4].y, c.rects()[0].y));
    CHECK(c.press(c.rects()[2].center()));
    CHECK_EQ(c.selected(), 2);
    CHECK(!c.isEditing());
    c.setBounds({0, 0, 160, 60}); // 32 each: two a row, three rows, scrolled
    CHECK(near(c.rects()[2].x, c.rects()[0].x));
    const double top = c.rects()[0].y;
    CHECK(c.press({20, 50}));
    c.move({20, 10});
    c.release();
    CHECK(c.rects()[0].y < top);
    CHECK_EQ(c.selected(), 2); // a drag chooses nothing
    CHECK(c.key(Key::Right));
    CHECK_EQ(c.selected(), 3);
    checkPaint(c);

    c.setBounds({0, 0, 0, 0}); // no room: the keyboard still chooses
    CHECK(c.key(Key::Right));
    CHECK_EQ(c.selected(), 4);

    ChoiceMenu m;
    m.choices = {"Sine", "Saw"};
    m.value.setRange(0, 1);
    m.setBounds({0, 0, 160, 40});
    int asked = 0;
    m.onRequest = [&](Request r) { asked += r == Request::Menu; };
    CHECK(m.press({80, 20}));
    CHECK_EQ(asked, 0); // not before the finger leaves it
    CHECK(m.release());
    CHECK_EQ(asked, 1);
    m.press({80, 20});
    m.move({80, 500});
    m.release();
    CHECK_EQ(asked, 1); // dragged away
    CHECK(m.choose(1));
    CHECK(!m.choose(2));
    CHECK_EQ(m.selected(), 1);
    checkPaint(m);
}

void testButtonAndText()
{
    PushButton b;
    b.value.setRange(0, 1);
    b.setBounds({0, 0, 80, 60});
    std::string trace;
    record(b, trace);
    CHECK(b.press({40, 30}));
    CHECK(b.down());
    CHECK(b.release());
    CHECK(!b.down());
    CHECK_EQ(trace, std::string("BUUE"));
    b.tap = true;
    b.press({40, 30});
    b.release();
    CHECK(b.down());
    CHECK(b.animating());
    CHECK(!b.tick(0.05));
    CHECK(b.tick(0.05));
    CHECK(!b.down());
    trace.clear();
    b.press({40, 30});
    b.release();
    b.press({40, 30}); // again before it came up: two presses
    CHECK_EQ(trace, std::string("BUUEBU"));
    b.cancel();
    CHECK(!b.down());
    CHECK(!b.animating());
    checkPaint(b);

    TextBox x;
    x.setBounds({0, 0, 200, 60});
    std::string got;
    x.onText = [&](const std::string &w) { got = w; };
    CHECK(x.cursor({100, 30}) == Cursor::Text);
    CHECK(x.commitText("caf\xC3\xA9"));
    CHECK_EQ(got, std::string("caf\xC3\xA9"));
    x.commitText(std::string(TextBox::kMax - 1, 'a') + "\xC3\xA9");
    CHECK_EQ(x.text.size(), TextBox::kMax - 1);
    checkPaint(x);
    x.field = false;
    CHECK(!x.commitText("no"));
    checkPaint(x);
}

void testPoints()
{
    PointsPad p;
    p.balls.resize(2);
    p.balls[0].x = 0.25;
    p.balls[1].x = 0.75;
    p.setBounds({0, 0, 100, 100});
    std::string trace;
    record(p, trace);
    std::vector<std::size_t> up;
    p.onBallUp = [&](std::size_t i) { up.push_back(i); };
    CHECK(p.press({20, 50}, {false, false, 1}));
    CHECK(p.press({30, 50}, {false, false, 2})); // nearest is taken: the other one
    CHECK(!p.press({50, 50}, {false, false, 3}));
    CHECK(p.held(0) && p.held(1));
    p.set(0, 0.9, 0.9); // in a hand: stays
    CHECK(near(p.balls[0].x, 0.2));
    p.move({60, 10}, {false, false, 2});
    CHECK(near(p.balls[1].x, 0.6) && near(p.balls[1].y, 0.9));
    CHECK_EQ(p.changed(), 1U);
    CHECK(p.release({false, false, 1}));
    CHECK(p.isEditing());
    CHECK(p.release({false, false, 2}));
    CHECK(!p.isEditing());
    CHECK_EQ(up.size(), 2U);
    CHECK_EQ(trace.front(), 'B');
    CHECK_EQ(trace.back(), 'E');
    p.press({20, 50}, {false, false, 1});
    p.press({60, 10}, {false, false, 2});
    p.move({0, 0}, {false, false, 2});
    CHECK(p.cancel());
    CHECK(near(p.balls[1].x, 0.6));
    CHECK(!p.held(0));
    checkPaint(p);
}

void testMultiAndAdsr()
{
    MultiSlider m;
    m.values.assign(4, 0);
    m.setBounds({0, 0, 409, 100}); // bars of 100
    CHECK(m.press({50, 100}));
    CHECK(near(m.values[0], 0));
    m.move({350, 0}); // drawn across: each bar on the way
    CHECK(near(m.values[1], 0.33) && near(m.values[2], 0.67) && near(m.values[3], 1));
    m.cancel();
    CHECK(near(m.values[3], 0));
    CHECK(m.key(Key::Up));
    CHECK(m.values[m.current()] > 0);
    checkPaint(m);
    m.horizontal = true;
    checkPaint(m);

    AdsrEditor e;
    e.setBounds({0, 0, 332, 152});
    const std::array<double, 4> before = e.values;
    CHECK(!e.press({160, 140})); // out of reach of any handle
    CHECK(e.press(e.handles()[2]));
    e.move({e.handles()[2].x, -50});
    CHECK(near(e.values[2], 1));
    e.cancel();
    CHECK(e.values == before);
    e.press(e.handles()[0]);
    e.move({1000, 20});
    CHECK(near(e.values[0], 2));
    e.release();
    checkPaint(e);
}

void testCurve()
{
    CurveEditor c;
    c.setBounds({0, 0, 100, 100});
    CHECK(c.press({50, 20}));
    CHECK_EQ(c.keys.size(), 3U);
    CHECK_EQ(c.selected(), 1);
    CHECK(near(c.keys[1].t, 0.5) && near(c.keys[1].v, 0.8));
    c.move({200, 100});
    CHECK(near(c.keys[1].t, 0.99) && near(c.keys[1].v, 0));
    c.release();
    CHECK(c.setCurve(pxs::core::timeline::kHold));
    checkPaint(c);
    CHECK(!c.doubleClick({0, 100})); // the ends stay
    CHECK(c.doubleClick(c.at(1)));
    CHECK_EQ(c.keys.size(), 2U);
    c.press({50, 50});
    c.cancel();
    CHECK_EQ(c.keys.size(), 2U);
}

void testBezier()
{
    namespace tl = pxs::core::timeline;
    CurveEditor c;
    c.setBounds({0, 0, 100, 100});
    c.press({50, 50});
    c.release();
    CHECK(!c.handleAt(0, true)); // no Bezier yet, no handle
    for (const int curve : {0, 1, 2, 3, 4, 5, tl::kBezier, tl::kHold}) {
        CHECK(c.setCurve(curve));
        checkPaint(c);
    }
    CHECK(!c.setCurve(42));
    CHECK(!c.setCurve(-1));
    CHECK(c.press(c.at(0)));
    c.release();
    CHECK(c.setCurve(tl::kBezier));
    CHECK(c.press(c.at(1)));
    c.release();
    CHECK(c.setCurve(tl::kBezier));
    // automatic: flat, a third of the way
    CHECK(c.handleAt(0, true) && near(c.handleAt(0, true)->x, 50. / 3, 0.01) && near(c.handleAt(0, true)->y, 100, 0.01));
    CHECK(c.handleAt(1, false) && c.handleAt(1, true) && c.handleAt(2, false));
    CHECK(!c.handleAt(0, false) && !c.handleAt(2, true));
    checkPaint(c);

    // out handle of the middle key: the in handle turns with it
    std::string trace;
    record(c, trace);
    CHECK(c.press(*c.handleAt(1, true)));
    CHECK(c.move({70, 30}));
    c.release();
    CHECK_EQ(trace, std::string("BUE"));
    CHECK(near(c.keys[1].outDt, 0.2) && near(c.keys[1].outDv, 0.2));
    CHECK(c.keys[1].inDt < 0);
    CHECK(near(c.keys[1].inDv / c.keys[1].inDt, c.keys[1].outDv / c.keys[1].outDt));
    CHECK_EQ(c.keys.size(), 3U); // a handle adds no key
    // the line drawn is the timeline's: it leaves the key upwards
    CHECK(tl::curveAt(c.keys, 0.55) > 0.5);

    const double inDv = c.keys[1].inDv; // Alt: alone
    CHECK(c.press(*c.handleAt(1, true)));
    c.move({60, 90}, {false, true, 0});
    c.release();
    CHECK(near(c.keys[1].inDv, inDv));
    CHECK(c.keys[1].outDv < 0);

    // never beyond the other key, nor behind its own
    CHECK(c.press(*c.handleAt(1, true)));
    c.move({500, -500});
    CHECK(near(c.keys[1].outDt, 0.5) && near(c.keys[1].outDv, 0.5));
    c.move({-500, 500});
    CHECK(c.keys[1].outDt > 0 && c.keys[1].outDt < 1e-5);
    CHECK(c.cancel());
    CHECK(c.keys[1].outDv < 0);

    CHECK(c.press(*c.handleAt(2, false))); // the in handle of the last key
    c.move({80, 40});
    c.release();
    CHECK(c.keys[2].inDt < 0 && c.keys[2].inDv < 0);
    CHECK(c.doubleClick(*c.handleAt(2, false))); // automatic again
    CHECK(!c.keys[2].hasIn());
    CHECK_EQ(c.keys.size(), 3U);
    CHECK(c.press(c.at(1)));
    c.release();
    CHECK(c.automaticHandles());
    CHECK(!c.keys[1].hasIn() && !c.keys[1].hasOut());
    CHECK(!c.automaticHandles());

    // a key added inside a Bezier segment splits it into two
    CHECK(c.press({25, 20}));
    c.release();
    CHECK_EQ(c.keys[1].curve, tl::kBezier);
    checkPaint(c);
    c.readOnly = true;
    CHECK(!c.press(*c.handleAt(0, true)));
    checkPaint(c);
}

void testColor()
{
    for (const Rgb c : {Rgb{1, 0, 0}, Rgb{0, 1, 0}, Rgb{0, 0, 1}, Rgb{0.2, 0.7, 0.4}, Rgb{1, 1, 1}, Rgb{0, 0, 0}}) {
        const Rgb back = toRgb(toHsv(c));
        CHECK(near(back.r, c.r) && near(back.g, c.g) && near(back.b, c.b));
    }
    CHECK_EQ(toHex({1, 0.5, 0}), std::string("#FF8000"));
    CHECK(hueColor(0) == Color::rgb(0x52c9e0));

    ColorPicker p;
    p.setBounds({0, 0, 200, 240});
    p.setValue({0, 0, 1});
    p.setValue({0.5, 0.5, 0.5}); // a grey keeps the hue
    CHECK(near(p.hsv().h, 2. / 3));
    p.setValue({0, 0, 1});
    CHECK(p.press({p.squareRect().x, p.squareRect().y}));
    CHECK(near(p.value().r, 1) && near(p.value().b, 1));
    p.cancel();
    CHECK(near(p.value().r, 0));
    CHECK(p.press(p.hueRect().center()));
    CHECK(near(p.hsv().h, 0.5));
    p.release();
    checkPaint(p);

    ColorSwatch s;
    s.setBounds({0, 0, 100, 60});
    int asked = 0;
    s.onRequest = [&](Request r) { asked += r == Request::ColorSheet; };
    CHECK(s.press({50, 30}));
    CHECK(s.release());
    CHECK_EQ(asked, 1);
    CHECK(s.choose({1, 0, 0}));
    checkPaint(s);
}

// A step is its own rounding: no value leaves the grid for the sake of the decimals shown
void testStepGrid()
{
    for (const double step : {0.25, 0.125, 0.025, 2.5, 0.00001}) {
        Number n;
        n.setRange(0, 10);
        n.setStep(step);
        n.edit(step * 1.01);
        CHECK(near(n.value(), step, 1e-12));
    }
    for (const double step : {1. / 3, 2. / 3, 5. / 3, 20. / 3}) { // no decimal writes these: four are enough
        Number third;
        third.setRange(0, 100);
        third.setStep(step);
        CHECK_EQ(third.decimals, 4);
    }
    Number n;
    n.setStep(0.1);
    n.setRange(0.05, 1.05); // the range set after the step
    n.edit(0.16);
    CHECK(near(n.value(), 0.15, 1e-12));
    CHECK_EQ(n.text(), std::string("0.15"));
}

void testCancelKeepsWhatCameFromOutside()
{
    PointsPad p;
    p.balls.resize(3);
    p.balls[1].x = 0.9;
    p.setBounds({0, 0, 100, 100});
    CHECK(p.press({50, 50})); // takes ball 0
    p.set(2, 0.1, 0.2);
    CHECK(p.cancel());
    CHECK(near(p.balls[0].x, 0.5));
    CHECK(near(p.balls[2].x, 0.1) && near(p.balls[2].y, 0.2));
    // a ball let go of, then told a newer place
    CHECK(p.press({50, 50}, {false, false, 1}));
    CHECK(p.press({90, 50}, {false, false, 2}));
    CHECK(p.release({false, false, 1}));
    p.set(0, 0.3, 0.3);
    CHECK(p.cancel());
    CHECK(near(p.balls[0].x, 0.3));
}

void testNoChoiceDuringAGesture()
{
    ChoiceButtons c;
    c.choices.assign(12, "x");
    c.value.setRange(0, 11);
    c.setBounds({0, 0, 160, 60});
    int begins = 0;
    c.onEdit = [&](Edit e) { begins += e == Edit::Begin; };
    CHECK(c.press(c.rects()[0].center()));
    CHECK(!c.choose(1));
    CHECK_EQ(begins, 1);
    CHECK(c.release());
}

// What sets a value at once (a double tap, a key) says it as a drag does: a host that listens to Update alone must see it
void testInstantIsUpdated()
{
    const auto said = [](Control &c, auto gesture) {
        std::vector<Edit> edits;
        c.onEdit = [&](Edit e) { edits.push_back(e); };
        CHECK(gesture());
        c.onEdit = nullptr;
        return edits;
    };
    const std::vector<Edit> once{Edit::Begin, Edit::Update, Edit::End};
    XYPad pad;
    pad.setBounds({0, 0, 120, 120});
    pad.x.defaultValue = pad.y.defaultValue = 0.5;
    pad.x.setValue(0.9);
    pad.y.setValue(0.1);
    CHECK(said(pad, [&] { return pad.doubleClick({60, 60}); }) == once);
    CHECK(near(pad.x.value(), 0.5) && near(pad.y.value(), 0.5));
    CHECK(said(pad, [&] { return pad.key(Key::Left); }) == once);
    CHECK(said(pad, [&] { return pad.key(Key::Reset); }) == once);
    Slider slider;
    slider.setBounds({0, 0, 120, 40});
    CHECK(said(slider, [&] { return slider.key(Key::Up); }) == once);
    RangeKnob knob;
    knob.setBounds({0, 0, 90, 110});
    CHECK(said(knob, [&] { return knob.key(Key::Up); }) == once);
    ChoiceButtons choice; // says it itself: once all the same
    choice.choices.assign(3, "x");
    choice.value.setRange(0, 2);
    choice.setBounds({0, 0, 160, 60});
    CHECK(said(choice, [&] { return choice.choose(1); }) == once);
}

void testSectionCapitals()
{
    Section s;
    s.label = "sc\xC3\xA8ne \xC5\x93 \xC3\xB7";
    s.setBounds({0, 0, 200, 30});
    DrawList d;
    s.paint(graphite(), d);
    CHECK_EQ(d.commands().front().text, std::string("SC\xC3\x88NE \xC5\x92 \xC3\xB7"));
}

void testRangeSlider()
{
    RangeSlider r;
    r.setRange(0, 100);
    r.set(20, 60);
    r.setBounds({0, 0, 228, 40}); // 200 pixels of travel
    std::string trace;
    record(r, trace);
    CHECK(r.press({14 + 40, 20})); // the low handle
    r.move({14 + 60, 20});
    CHECK(near(r.low.value(), 30) && near(r.high.value(), 60));
    r.move({14 + 190, 20}); // stopped by the other
    CHECK(near(r.low.value(), 60) && near(r.high.value(), 60));
    r.cancel();
    CHECK(near(r.low.value(), 20));
    CHECK_EQ(trace, std::string("BUUC"));
    r.press({14 + 80, 20}); // between them: both, as wide as they were
    r.move({14 + 300, 20});
    CHECK(near(r.low.value(), 60) && near(r.high.value(), 100));
    r.move({14 + 60, 20});
    CHECK(near(r.low.value(), 10) && near(r.high.value(), 50));
    r.release();
    r.press({14 + 180, 20}); // outside: the nearest comes
    CHECK(near(r.high.value(), 90));
    r.release();
    r.minSpan = 10;
    r.press({14 + 20, 20});
    r.move({14 + 200, 20});
    CHECK(near(r.low.value(), 80));
    r.release();
    r.set(70, 30); // in either order
    CHECK(near(r.low.value(), 30) && near(r.high.value(), 70));
    r.key(Key::Down); // the other handle
    CHECK(r.current() == RangeSlider::Part::High);
    r.key(Key::Right);
    CHECK(near(r.high.value(), 72));
    r.key(Key::Reset);
    CHECK(near(r.low.value(), 0) && near(r.high.value(), 100));
    r.set(100, 100); // both at an end: the one that can move is taken
    r.press({14 + 200, 20});
    r.move({14 + 100, 20});
    CHECK(near(r.low.value(), 50));
    r.release();
    r.focused = true;
    checkPaint(r);
    r.vertical = true;
    r.setBounds({0, 0, 40, 228});
    checkPaint(r);
    r.set(0, 50);
    r.press({20, 228 - 14});
    r.move({20, 228 - 14 - 40});
    CHECK(near(r.low.value(), 20));
    r.release();
}

void testAngleAndJog()
{
    AngleDial a;
    a.setBounds({0, 0, 200, 200});
    a.press({190, 100});
    CHECK(near(a.value.value(), 90));
    a.move({100, 10});
    CHECK(near(a.value.value(), 0));
    a.move({90, 10}); // past the top, on the other side
    CHECK(a.value.value() > 350);
    a.cancel();
    CHECK(near(a.value.value(), 0));
    a.key(Key::Left);
    CHECK(near(a.value.value(), 359));
    a.key(Key::Right);
    CHECK(near(a.value.value(), 0));
    CHECK(a.commitText("45"));
    CHECK_EQ(a.entryText(), std::string("45\xC2\xB0"));
    CHECK(near(a.value.value(), 45));
    checkPaint(a);

    JogWheel j;
    j.setBounds({0, 0, 200, 200});
    int ticks = 0;
    j.onHaptic = [&](Haptic) { ++ticks; };
    j.press({100, 10});
    for (int i = 1; i <= 101; ++i) j.move({100 + 90 * std::sin(i * 0.125), 100 - 90 * std::cos(i * 0.125)});
    CHECK(near(j.position, 101 * 0.125 / 6.283185307179586)); // two turns are two, not none
    CHECK_EQ(ticks, 48);
    j.cancel();
    CHECK(near(j.position, 0));
    j.key(Key::Left);
    CHECK(near(j.position, -1. / 24));
    checkPaint(j);
    CHECK(j.resetToDefault());
    CHECK(near(j.position, 0));
}

void testSprings()
{
    Fader f;
    f.value.setRange(-1, 1);
    f.spring = true;
    f.setBounds({0, 0, 200, 40});
    std::string trace;
    record(f, trace);
    f.press({200, 20});
    CHECK(near(f.value.value(), 1));
    CHECK(!f.release({false, false, 3})); // another finger
    CHECK(near(f.value.value(), 1));
    f.release();
    CHECK(near(f.value.value(), 0));
    CHECK_EQ(trace, std::string("BUUE"));
    checkPaint(f);

    XYPad p;
    for (Number *n : {&p.x, &p.y}) n->setRange(-1, 1);
    p.round = p.spring = true;
    p.setBounds({0, 0, 300, 224}); // a disc in the middle, 100 of radius inside its edge
    p.press({250, 12});
    CHECK(near(std::hypot(p.x.value(), p.y.value()), 1, 2e-3));
    p.move({150 + 50, 112});
    CHECK(near(p.x.value(), 0.5) && near(p.y.value(), 0));
    p.release();
    CHECK(near(p.x.value(), 0) && near(p.y.value(), 0));
    checkPaint(p);
}

void testInertia()
{
    XYPad p;
    for (Number *n : {&p.x, &p.y}) n->setRange(-1, 1);
    p.spring = true;
    p.setBounds({0, 0, 224, 224}); // 200 of travel
    std::string trace;
    record(p, trace);
    const auto fly = [&](int most) { // frames until it rests; how far it went past its default
        double past = 0;
        int n = 0;
        while (p.animating() && n < most) {
            p.tick(1. / 60);
            past = std::max(past, -p.x.value());
            CHECK(!p.round || std::hypot(p.x.value(), p.y.value()) <= 1 + 2e-3);
            ++n;
        }
        CHECK(n < most);
        CHECK(p.x.value() == p.x.defaultValue && p.y.value() == p.y.defaultValue);
        CHECK(!p.isEditing());
        return past;
    };
    const auto pull = [&] {
        p.press({212, 112}); // x: 1
        for (int i = 0; i < 30; ++i) p.tick(1. / 60);
        CHECK(p.release());
    };
    p.swing = pxs::core::physics::swinging(0.01);
    pull();
    CHECK(p.isEditing() && near(p.x.value(), 1)); // on its way: the same gesture
    CHECK(fly(120) < 0.02);                       // no swing
    CHECK_EQ(trace.substr(0, 2), std::string("BU"));
    CHECK_EQ(trace.find('E'), trace.size() - 1); // one gesture
    p.swing = pxs::core::physics::swinging(0.5);
    pull();
    const double some = fly(300);
    p.swing = pxs::core::physics::swinging(1);
    pull();
    const double more = fly(600);
    CHECK(some > 0.02 && more > some);

    // thrown: the hand's speed carries it on
    p.press({112, 112});
    for (int i = 1; i <= 6; ++i) {
        p.move({112 + 10. * i, 112});
        p.tick(1. / 60);
    }
    const double left = p.x.value();
    p.release();
    p.tick(1. / 60);
    CHECK(p.x.value() > left);

    // caught on its way: a gesture ends, another begins
    trace.clear();
    CHECK(p.press({162, 112}));
    CHECK_EQ(trace, std::string("EBU"));
    CHECK(near(p.x.value(), 0.5));
    CHECK(p.cancel());
    CHECK(!p.animating());

    // a reset, a double click and a key catch it too; Escape puts it back where the hand took it
    pull();
    p.tick(1. / 60);
    CHECK(p.resetToDefault());
    CHECK(!p.animating() && p.x.value() == 0);
    pull();
    CHECK(p.doubleClick({112, 112}));
    CHECK(!p.animating() && p.x.value() == 0);
    pull();
    CHECK(p.key(Key::Reset));
    CHECK(!p.animating() && p.x.value() == 0);
    pull();
    p.tick(1. / 60);
    CHECK(p.key(Key::Escape));
    CHECK(!p.animating() && p.x.value() == 0);
    pull();
    p.readOnly = true;
    CHECK(p.tick(1. / 60));
    CHECK(!p.isEditing());
    p.readOnly = false;

    // a disc it bounces in, a frame that lasted a second, a default elsewhere
    p.round = true;
    p.x.defaultValue = 0.5;
    p.press({112, 12});
    p.move({60, 20});
    p.tick(1. / 60);
    p.release();
    p.tick(1);
    CHECK(std::isfinite(p.x.value()));
    fly(600);

    // taken off its surface on its way: nothing is left open
    Surface s;
    s.add(p);
    p.round = false;
    CHECK(s.down({212, 112}, 0, Surface::Device::Mouse));
    s.up({212, 112}, 0.5);
    CHECK(p.isEditing());
    s.remove(p);
    CHECK(!p.isEditing());
}

void testSteps()
{
    StepGrid g;
    g.resize(2, 8);
    g.setBounds({0, 0, 160, 40});
    std::string trace;
    record(g, trace);
    g.press({10, 10});
    g.move({150, 10}); // a quick hand skips none
    g.release();
    for (std::size_t i = 0; i < 8; ++i) CHECK(g.on(0, i) && !g.on(1, i));
    g.press({30, 10}); // on: this drag takes off
    g.move({50, 10});
    CHECK(!g.on(0, 1) && !g.on(0, 2));
    g.cancel();
    CHECK(g.on(0, 1) && g.on(0, 2));
    g.single = true;
    g.press({10, 30});
    g.release();
    CHECK(g.on(1, 0) && !g.on(0, 0));
    g.resize(3, 4);
    CHECK(g.on(1, 0) && g.on(0, 3) && !g.on(2, 0));
    g.key(Key::Down);
    g.key(Key::Activate);
    CHECK(g.on(2, 0));
    g.playhead = 1;
    g.focused = true;
    checkPaint(g);
    g.resize(0, 5000);
    CHECK_EQ(g.rows(), std::size_t(1));
    CHECK_EQ(g.columns(), StepGrid::kMaxColumns);
    checkPaint(g);
}

void testKeys()
{
    PadGrid pads;
    pads.setBounds({0, 0, 400, 200});
    std::string trace;
    pads.onEdit = [&](Edit e) { trace += "BUEC"[static_cast<int>(e)]; };
    Surface s;
    s.add(pads);
    const auto finger = [](int i) { return Modifiers{false, false, i}; };
    // the same pad struck fast: no strike is taken for a double tap
    for (int i = 0; i < 4; ++i) {
        CHECK(s.down({50, 50}, i * 0.1, Surface::Device::Touch, finger(1)));
        CHECK(near(pads.level(0), 1));
        s.up({50, 50}, i * 0.1 + 0.05, finger(1));
        CHECK(near(pads.level(0), 0));
    }
    CHECK_EQ(trace, std::string("BUUEBUUEBUUEBUUE"));
    trace.clear();
    s.down({50, 50}, 5, Surface::Device::Touch, finger(1));
    s.down({350, 150}, 5, Surface::Device::Touch, finger(2));
    CHECK_EQ(pads.changed(), std::size_t(7));
    s.down({60, 50}, 5, Surface::Device::Touch, finger(3)); // on the first one again
    s.up({50, 50}, 6, finger(1));
    CHECK(near(pads.level(0), 1)); // still under a finger
    s.cancel(2); // all of them go up, each one told
    CHECK(near(pads.level(0), 0) && near(pads.level(7), 0));
    CHECK_EQ(trace, std::string("BUUUUC"));
    pads.set(3, 0.5);
    CHECK(near(pads.level(3), 0.5));
    pads.velocity = true;
    pads.press({50, 50});
    CHECK(pads.level(0) > 0.9);
    pads.release();
    pads.press({3, 3});
    CHECK(pads.level(0) < 0.4 && pads.level(0) > 0);
    pads.enabled = false;
    pads.move({4, 4});
    CHECK(near(pads.level(0), 0)); // disabled under the finger: no pad stays on
    pads.enabled = true;
    pads.focused = true;
    checkPaint(pads);

    Piano piano;
    piano.first = 60;
    piano.keys = 12; // seven white keys, five black
    piano.setBounds({0, 0, 140, 100});
    CHECK(piano.press({10, 90})); // C
    CHECK(near(piano.level(0), 1));
    piano.move({30, 90}); // glides to D
    CHECK(near(piano.level(0), 0) && near(piano.level(2), 1));
    piano.move({20, 20}); // C sharp, over the two
    CHECK(near(piano.level(1), 1) && near(piano.level(2), 0));
    piano.move({20, 300}); // off the keys, and back
    CHECK(near(piano.level(1), 0));
    piano.move({130, 90});
    CHECK(near(piano.level(11), 1));
    piano.release();
    CHECK(near(piano.level(11), 0));
    checkPaint(piano);
    for (const int first : {61, 127, -3}) {
        piano.first = first;
        piano.keys = 1;
        checkPaint(piano);
    }
}

void testTempoAndHold()
{
    TapTempo t;
    t.setBounds({0, 0, 200, 60});
    double now = 100;
    t.clock = [&] { return now; };
    for (int i = 0; i < 5; ++i) {
        CHECK(t.press({20, 30}));
        t.release();
        now += 0.4;
    }
    CHECK(near(t.value.value(), 150));
    now += 10; // a pause: the next taps start over
    t.tap();
    CHECK(near(t.value.value(), 150));
    now += 1;
    t.tap();
    CHECK(near(t.value.value(), 60));
    CHECK(t.tick(0.1));
    checkPaint(t);
    t.resetToDefault();
    CHECK(near(t.value.value(), 120));

    HoldButton h;
    h.label = "BLACKOUT";
    h.setBounds({0, 0, 100, 50});
    std::string trace;
    record(h, trace);
    h.press({10, 10});
    for (int i = 0; i < 9; ++i) h.tick(0.1);
    CHECK(!h.fired() && h.progress() > 0.8);
    checkPaint(h);
    h.release(); // too early
    CHECK_EQ(trace, std::string("BE"));
    h.press({10, 10});
    h.move({500, 10}); // away
    for (int i = 0; i < 20; ++i) h.tick(0.1);
    CHECK(!h.fired());
    h.release();
    trace.clear();
    h.press({10, 10});
    h.tick(60); // a host that stalled does not fire it
    CHECK(!h.fired());
    for (int i = 0; i < 20; ++i) h.tick(0.1);
    CHECK(h.fired());
    checkPaint(h);
    h.release();
    CHECK(!h.fired());
    CHECK_EQ(trace, std::string("BUUE"));
    trace.clear();
    h.key(Key::Activate);
    h.tick(0.2);
    h.key(Key::Escape);
    for (int i = 0; i < 20; ++i) h.tick(0.1);
    CHECK_EQ(trace, std::string(""));
    h.key(Key::Activate);
    for (int i = 0; i < 20; ++i) h.tick(0.1);
    CHECK_EQ(trace, std::string("BUUE"));
    CHECK(!h.fired());
}

void testGradient()
{
    GradientEditor g;
    g.setBounds({0, 0, 224, 60}); // 200 of travel
    std::string trace;
    record(g, trace);
    int sheets = 0;
    g.onRequest = [&](Request r) { sheets += r == Request::ColorSheet ? 1 : 0; };
    CHECK(near(g.colorAt(0.25).g, 0.25));
    g.press({112, 10}); // one more, of the colour that was there
    CHECK_EQ(g.stops().size(), std::size_t(3));
    CHECK_EQ(g.selected(), 1);
    CHECK(near(g.stops()[1].at, 0.5) && near(g.stops()[1].color.r, 0.5));
    g.move({62, 10});
    CHECK(near(g.stops()[1].at, 0.25));
    g.move({62, 300}); // dragged away
    CHECK_EQ(g.stops().size(), std::size_t(2));
    g.move({62, 30}); // and back
    CHECK_EQ(g.stops().size(), std::size_t(3));
    g.release();
    CHECK_EQ(trace, std::string("BUUUUE"));
    CHECK(g.choose({1, 0, 0}));
    CHECK(near(g.stops()[1].color.r, 1) && near(g.stops()[1].color.g, 0));
    CHECK(g.doubleClick({62, 40}));
    CHECK_EQ(sheets, 1);
    checkPaint(g);
    // added at the front each time: the one added is the one selected, wherever the others moved
    g.setStops({{0, {}}, {1, {}}});
    for (int i = 0; i < 12; ++i) {
        const double x = 12 + 185 - 14 * i;
        g.press({x, 10});
        g.release();
        CHECK_EQ(g.stops().size(), static_cast<std::size_t>(i + 3));
        CHECK_EQ(g.selected(), 1);
        CHECK(near(g.stops()[1].at, (x - 12) / 200));
    }
    g.setStops({{0, {}}, {1, {}}});
    g.press({12, 10});
    g.move({12, 500}); // two stay
    CHECK_EQ(g.stops().size(), std::size_t(2));
    g.cancel();
    g.setStops({{0.5, {}}});
    CHECK_EQ(g.stops().size(), std::size_t(2)); // refused
}

} // namespace

// A ball that a physics brings to the hand is drawn where it is; a lost pointer puts it back
void aBallThatFollows()
{
    PointsPad p;
    p.setBounds({0, 0, 200, 200});
    p.balls.resize(1);
    p.set(0, 0.5, 0.5);
    CHECK(p.press({20, 20}));
    const double hand = p.balls[0].x;
    p.set(0, 0.4, 0.6);
    CHECK_EQ(p.balls[0].x, hand); // the hand's
    p.follow = true;
    p.set(0, 0.4, 0.6);
    CHECK(p.balls[0].x == 0.4 && p.balls[0].y == 0.6);
    p.cancel();
    CHECK(p.balls[0].x == 0.5 && p.balls[0].y == 0.5);
}

int main()
{
    FadeProgress progress;
    progress.setBounds({0, 0, 100, 8});
    progress.delay = 1;
    progress.duration = 3;
    progress.elapsed = 2;
    checkPaint(progress);
    DrawList bars;
    progress.paint(graphite(), bars);
    CHECK_EQ(bars.commands().size(), std::size_t(3));
    CHECK(near(bars.commands()[1].rect.w, 50));
    testStepGrid();
    testCancelKeepsWhatCameFromOutside();
    testNoChoiceDuringAGesture();
    testInstantIsUpdated();
    testSectionCapitals();
    testFader();
    testStepper();
    testViews();
    testToggleAndChoices();
    testButtonAndText();
    testPoints();
    testMultiAndAdsr();
    testCurve();
    testBezier();
    testColor();
    testRangeSlider();
    testAngleAndJog();
    testSprings();
    testInertia();
    testSteps();
    testKeys();
    testTempoAndHold();
    testGradient();
    aBallThatFollows();
    return pxs_test::finish("ui_widgets");
}
