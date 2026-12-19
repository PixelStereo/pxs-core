// The widgets of OSCQontrol's pages, without a window.
#include <pxs/ui/choices.h>
#include <pxs/ui/values.h>

#include "check.h"

#include <cmath>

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

    ChoiceMenu m;
    m.choices = {"Sine", "Saw"};
    m.value.setRange(0, 1);
    m.setBounds({0, 0, 160, 40});
    int asked = 0;
    m.onRequest = [&](Request r) { asked += r == Request::Menu; };
    CHECK(m.press({80, 20}));
    CHECK_EQ(asked, 1);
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

} // namespace

int main()
{
    testFader();
    testStepper();
    testViews();
    testToggleAndChoices();
    testButtonAndText();
    return pxs_test::finish("ui_widgets");
}
