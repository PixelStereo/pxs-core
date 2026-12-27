#include <pxs/core/controls/control.h>
#include <pxs/core/controls/filter_runner.h>
#include <pxs/core/controls/motion.h>

#include "check.h"

#include <cmath>

using namespace pxs::core::controls;
using Kind = Control::Kind;
namespace interaction = pxs::core::interaction;
namespace filter = pxs::core::filter;

namespace {

Control made(Kind kind)
{
    Control c = Control::fromJson(std::string(R"({"id":"7","name":"Level","key":"level","kind":")") + Control::kindKey(kind) + "\"}");
    return c;
}

// Every kind goes through its JSON and comes back the same
void roundTrips()
{
    for (int k = 0; k < Control::kKindCount; ++k) {
        Control c = made(static_cast<Kind>(k));
        CHECK_EQ(c.id, 7u);
        CHECK_EQ(c.name, std::string("Level"));
        CHECK(c.kind == static_cast<Kind>(k));
        const Control back = Control::fromJson(c.toJson());
        CHECK_EQ(back.toJson(), c.toJson());
    }
    Control slider = made(Kind::Slider);
    slider.min = -10, slider.max = 10, slider.step = 0.5, slider.def = 2, slider.value = 3.5, slider.unit = " Hz";
    slider.group = 42, slider.span = 3, slider.widget = "vfader", slider.accent = "#12ab34", slider.curve = 2.5;
    slider.gx = 1, slider.gy = 2, slider.gw = 3, slider.gh = 4;
    slider.boundScope = 9, slider.boundParam = "/layer/opacity", slider.boundLabel = "Layer:/layer/opacity";
    slider.physics.mode = pxs::core::physics::Settings::MassSpring, slider.physics.friction = 7;
    slider.targets = {Target{3, "/a", 0, 100, 2, 1, ""}};
    slider.feedback = 0;
    const Control back = Control::fromJson(slider.toJson());
    CHECK_EQ(back.min, -10.0);
    CHECK_EQ(back.value, 3.5);
    CHECK_EQ(back.unit, std::string(" Hz"));
    CHECK_EQ(back.group, 42u);
    CHECK_EQ(back.span, 3);
    CHECK_EQ(back.widget, std::string("vfader"));
    CHECK_EQ(back.accent, std::string("#12ab34"));
    CHECK_EQ(back.curve, 2.5);
    CHECK(back.gw == 3 && back.gh == 4 && back.gx == 1 && back.gy == 2);
    CHECK_EQ(back.boundScope, 9u);
    CHECK_EQ(back.boundParam, std::string("/layer/opacity"));
    CHECK(back.physics.mode == pxs::core::physics::Settings::MassSpring && back.physics.friction == 7);
    CHECK_EQ(back.targets.size(), 1u);
    CHECK(back.targets[0].scope == 3 && back.targets[0].path == "/a" && back.targets[0].outMax == 100 && back.targets[0].axis == 1);
    CHECK_EQ(back.feedback, 0);
    CHECK(back.macro() && back.bound());
}

// What a file or a page holds is brought within bounds, never refused
void readsWithinBounds()
{
    const Control c = Control::fromJson(
        R"({"kind":"slider","min":5,"max":1,"step":-3,"default":99,"value":"x","span":9,"curve":1000,"widget":"no way!","accent":"red"})");
    CHECK(c.max > c.min);
    CHECK(c.step >= 1e-6);
    CHECK(c.def >= c.min && c.def <= c.max);
    CHECK(c.value >= c.min && c.value <= c.max);
    CHECK_EQ(c.span, 4);
    CHECK_EQ(c.curve, 10.0);
    CHECK(c.widget.empty() && c.accent.empty());
    const Control fed = Control::fromJson(R"({"kind":"slider","targets":[{"path":"/a"},{"path":""},{"path":"/b"}],"feedback":1})");
    CHECK_EQ(fed.targets.size(), 2u); // a target without a path is dropped
    CHECK_EQ(fed.feedback, 1);
    CHECK_EQ(Control::fromJson(R"({"kind":"slider","targets":[{"path":"/a"}],"feedback":5})").feedback, -1); // no such target
    CHECK_EQ(Control::fromJson("not json").name, std::string("Control"));
    CHECK_EQ(Control::fromJson("[1,2]").id, 0u);

    const Control choice = Control::fromJson(R"({"kind":"choice","choices":["Red","Green"],"value":9})");
    CHECK_EQ(choice.value, 1.0);
    const Control bare = Control::fromJson(R"({"kind":"choice"})");
    CHECK_EQ(bare.choices.size(), 2u); // A, B
    const Control multi = Control::fromJson(R"({"kind":"multi","count":1000,"min":0,"max":1,"values":[2,-1,0.5]})");
    CHECK_EQ(multi.count, Control::kMultiMax);
    CHECK(multi.multi[0] == 1 && multi.multi[1] == 0 && multi.multi[2] == 0.5);
    const Control points = Control::fromJson(R"({"kind":"points","count":2,"min":0,"max":10,"points":[[5,50],[-3]]})");
    CHECK(points.points[0][0] == 5 && points.points[0][1] == 10 && points.points[1][0] == 0);
    const Control adsr = Control::fromJson(R"({"kind":"adsr","adsr":[9,9,9,9],"max":2})");
    CHECK_EQ(adsr.adsr[2], 1.0);
    CHECK_EQ(adsr.adsr[0], 2.0);
    const Control color = Control::fromJson(R"({"kind":"color","rgb":[2,-1]})");
    CHECK_EQ(color.rgb[0], 1.0);
    CHECK_EQ(color.rgb[1], 0.0);
    CHECK_EQ(color.rgb[2], 1.0);
}

void textIsCut()
{
    std::string words;
    for (int i = 0; i < Control::kTextMax + 10; ++i) words += "é"; // two bytes each: cut by characters, never in half
    const Control c = Control::fromJson(R"({"kind":"text","text":")" + words + "\"}");
    CHECK_EQ(c.text.size(), static_cast<std::size_t>(Control::kTextMax) * 2);
    CHECK_EQ(c.text.substr(0, 2), std::string("é"));
    Control named = made(Kind::Slider);
    std::string longName;
    for (int i = 0; i < 100; ++i) longName += "ü";
    named.applyProps(R"({"name":")" + longName + "\"}");
    CHECK_EQ(named.name.size(), 120u); // 60 characters
}

void ids()
{
    CHECK_EQ(Control::fromJson(R"({"id":"18446744073709551615"})").id, 18446744073709551615ull);
    CHECK_EQ(Control::fromJson(R"({"id":"-1"})").id, 0u);
    CHECK_EQ(Control::fromJson(R"({"id":12})").id, 0u); // a number would lose a 64-bit id: ids are text
    CHECK_EQ(Control::fromJson(R"({"id":"99999999999999999999999"})").id, 0u);
}

void props()
{
    Control c = made(Kind::Slider);
    c.boundParam = "/p";
    c.applyProps(R"({"min":-5,"max":5,"step":0.1,"unit":"123456789012","curve":0.01,"widget":"Knob","accent":"#ABCDEF","junk":1})");
    CHECK(c.min == -5 && c.max == 5 && c.step == 0.1);
    CHECK(c.ownRange); // the tile's range is its own from the first change
    CHECK_EQ(c.unit, std::string("12345678"));
    CHECK_EQ(c.curve, 0.1);
    CHECK_EQ(c.widget, std::string("knob"));
    CHECK_EQ(c.accent, std::string("#abcdef"));
    c.applyProps(R"({"ownRange":false})");
    CHECK(!c.ownRange);

    Control macro = made(Kind::Slider);
    macro.targets = {Target{0, "/a", 0, 1, 1, 0, ""}, Target{0, "/b", 0, 1, 1, 0, ""}, Target{0, "/c", 0, 1, 1, 0, ""}};
    macro.feedback = 2;
    macro.applyProps(R"({"targets":[{"i":2,"min":3,"curve":99},{"i":0,"axis":1},{"i":7}]})"); // /b is left out, 7 does not exist
    CHECK_EQ(macro.targets.size(), 2u);
    CHECK(macro.targets[0].path == "/c" && macro.targets[0].outMin == 3 && macro.targets[0].curve == 10);
    CHECK(macro.targets[1].path == "/a" && macro.targets[1].axis == 1);
    CHECK_EQ(macro.feedback, 0); // the same target, wherever it is now

    Control multi = made(Kind::Multi);
    multi.applyProps(R"({"count":1e300})"); // more than an int holds
    CHECK_EQ(multi.count, Control::kMultiMax);
    multi.applyProps(R"({"count":0})");
    CHECK_EQ(multi.count, 2);
    Control balls = made(Kind::Points);
    balls.applyProps(R"({"balls":[{"name":"A","x":"/x","minX":0,"maxX":-1},{"y":"nope"}]})");
    CHECK_EQ(balls.balls.size(), 2u);
    CHECK_EQ(balls.count, 2);
    CHECK_EQ(balls.balls[0].px, std::string("/x"));
    CHECK(balls.balls[0].maxX > balls.balls[0].minX);
    CHECK(balls.balls[1].py.empty()); // not an address
}

void helpers()
{
    CHECK_EQ(Control::cleanWidget("VFader"), std::string("vfader"));
    CHECK(Control::cleanWidget("a-b").empty() && Control::cleanWidget("abcdefghijklm").empty());
    CHECK(Control::cleanAccent("#ZZZZZZ").empty() && Control::cleanAccent("#fff").empty());
    CHECK(Control::kindFromKey("pad") == Kind::Pad);
    CHECK(Control::kindFromKey("???") == Kind::Slider);
    CHECK_EQ(std::string(Control::kindName(Kind::Pad)), std::string("2D Slider"));
    Control s = made(Kind::Slider);
    s.min = 0, s.max = 10, s.value = 4;
    CHECK_EQ(s.clamped(99), 10.0);
    CHECK_EQ(s.clamped(std::nan("")), 4.0);
    Control t = made(Kind::Toggle);
    CHECK(t.clamped(0.4) == 0 && t.clamped(0.5) == 1);
    Control choice = made(Kind::Choice);
    choice.choices = {"a", "b", "c"};
    CHECK_EQ(choice.clamped(7.4), 2.0);
    CHECK_EQ(made(Kind::Pad).numberSources().size(), 2u);
    CHECK_EQ(made(Kind::Adsr).numberSources().size(), 4u);
    Control pts = made(Kind::Points);
    pts.count = 3;
    CHECK_EQ(pts.numberSources().size(), 6u);
    CHECK(made(Kind::Toggle).numberSources().empty());
    Control bound = made(Kind::Pad);
    bound.boundParam = "/x", bound.boundParam2 = "/y";
    Ball b;
    b.apply(R"({"accent":"#AB12cd"})");
    CHECK_EQ(b.accent, std::string("#ab12cd"));
    b.apply(R"({"accent":"#;x:url"})"); // it goes into the page's style: a colour or nothing
    CHECK(b.accent.empty());
    b.px = "/bx";
    bound.balls = {b};
    CHECK_EQ(bound.boundPaths().size(), 3u);
    Control moving = made(Kind::Slider);
    CHECK(!moving.moving());
    moving.physics.mode = pxs::core::physics::Settings::Interpolate;
    CHECK(moving.moving());
    CHECK(!made(Kind::Toggle).physical());
    Control text = made(Kind::Text);
    const auto before = text.numbers();
    text.text = "other words";
    CHECK(text.numbers() != before);
}

void wire()
{
    Control c = made(Kind::Slider);
    c.boundParam = "/p";
    c.boundLabel = "Device:/p";
    c.canReset = true;
    const std::string wire = c.wireJson();
    CHECK(wire.find("\"dest\":\"Device:/p\"") != std::string::npos);
    CHECK(wire.find("\"reset\":true") != std::string::npos);
    CHECK(wire.find("\"unit\"") != std::string::npos);       // the page is told of the unit even when empty
    CHECK(c.toJson().find("\"unit\"") == std::string::npos); // the file is not
    Control macro = made(Kind::Toggle);
    macro.targets = {Target{}};
    CHECK(macro.wireJson().find("\"dest\":\"1 target\"") != std::string::npos);
}

void filters()
{
    // A stage's settings are brought within their range, its name cut, its own ADSR dropped; at most kFiltersMax
    std::vector<interaction::Stage> stages(12, interaction::Stage::made(filter::Kind::Clamp));
    stages[0].a = -1000, stages[0].b = 1000;
    stages[0].name = std::string(100, 'n');
    stages[0].adsrControl = "somebody";
    const auto clean = cleanFilters(stages);
    CHECK_EQ(clean.size(), static_cast<std::size_t>(kFiltersMax));
    const filter::Setting a = filter::setting(filter::Kind::Clamp, 0);
    CHECK(clean[0].a >= a.min && clean[0].a <= a.max);
    CHECK_EQ(clean[0].name.size(), 40u);
    CHECK(clean[0].adsrControl.empty());
    CHECK(!anyFilterOn({}));
    stages[0].enabled = false;
    CHECK(anyFilterOn(stages));
    for (auto &s : stages) s.enabled = false;
    CHECK(!anyFilterOn(stages));
    CHECK_EQ(filtersFromJson(R"([1,{"kind":"damper"},"x"])").size(), 1u);
    CHECK_EQ(filtersFromJson(R"([{"type":"clamp"},{"type":"no such filter"}])").size(), 1u);
    CHECK(filtersFromJson("{}").empty());
    CHECK_EQ(filtersFromJson(filtersToJson(clean)).size(), clean.size());

    Control s = made(Kind::Slider);
    s.filters = {interaction::Stage::made(filter::Kind::Damper)};
    CHECK_EQ(Control::fromJson(s.toJson()).filters.size(), 1u);
    Control t = made(Kind::Pad);
    t.filters = s.filters;
    CHECK(Control::fromJson(t.toJson()).filters.empty()); // a pad has none
}

void aFilterNameIsCutBetweenCharacters()
{
    auto stage = pxs::core::interaction::Stage::made(pxs::core::filter::Kind::Average);
    for (int i = 0; i < 41; ++i) stage.name += "\xC3\xA9"; // é
    CHECK_EQ(cleanFilters({stage}).front().name.size(), std::size_t(80));
}

void catalog()
{
    const std::string text = filterCatalog();
    CHECK(text.find("\"filters\"") != std::string::npos && text.find("\"ops\"") != std::string::npos &&
          text.find("\"curves\"") != std::string::npos);
    CHECK(text.find("\"max\":" + std::to_string(kFiltersMax)) != std::string::npos);
    CHECK(text.find("(0 to 1 of the tile's range).") != std::string::npos); // Clamp on a tile
}

void runner()
{
    FilterRunner run;
    CHECK(!run.input(1, {}, std::nan("")));
    const auto out = run.input(1, {}, 0.25); // no stage: it goes through
    CHECK(out && std::abs(*out - 0.25) < 1e-9);
    CHECK(!run.active());
    const std::vector<interaction::Stage> damper{interaction::Stage::made(filter::Kind::Damper)};
    const auto first = run.input(2, damper, 0.0); // the first value is where it starts
    CHECK(first && *first == 0.0);
    const auto damped = run.input(2, damper, 1.0); // then it is the spring that follows
    CHECK(damped && *damped < 0.5);
    CHECK(run.active()); // a damper goes on by itself
    double last = damped ? *damped : 0;
    bool moved = false;
    for (int i = 0; i < 200; ++i)
        for (const auto &[id, v] : run.step(0.02)) {
            CHECK_EQ(id, 2u);
            moved = true;
            last = v;
        }
    CHECK(moved && last > 0.9);
    const auto trace = run.trace(2);
    CHECK(trace && trace->in == 1.0);
    CHECK(!run.trace(99));
    run.forget(2);
    CHECK(!run.trace(2));
    run.clear();
    CHECK(!run.active());
}

// The body of a control: its numbers in the 0..1 of their range, each by its own physics
void bodies()
{
    Control slider = made(Kind::Slider);
    slider.min = 10, slider.max = 30;
    CHECK(motion::toUnits(slider, {20}) == std::vector<double>{0.5});
    CHECK(motion::fromUnits(slider, {0.25}) == std::vector<double>{15});

    Control points = made(Kind::Points);
    Ball a, b;
    a.minX = 0, a.maxX = 10, a.minY = 0, a.maxY = 100;
    b.minX = 100, b.maxX = 200, b.minY = -1, b.maxY = 1;
    b.own = true;
    b.physics.mode = pxs::core::physics::Settings::Interpolate;
    points.balls = {a, b};
    double lo = 0, hi = 0;
    motion::rangeOf(points, 1, &lo, &hi); // the first ball's Y
    CHECK(lo == 0 && hi == 100);
    motion::rangeOf(points, 2, &lo, &hi); // the second ball's X
    CHECK(lo == 100 && hi == 200);
    CHECK(!motion::of(points, 1).on()); // the control's, which has none
    CHECK(motion::of(points, 3).on());  // the second ball's own
    CHECK(points.moving());

    // A slider with Interpolate follows where the hand is, and stops there
    slider.physics.mode = pxs::core::physics::Settings::Interpolate;
    motion::Body body;
    body.pos = {0}, body.vel = {0}, body.target = {1};
    body.held = true;
    bool moving = true;
    for (int i = 0; i < 400 && moving; ++i) moving = motion::step(slider, body, 0.01);
    CHECK(!moving);
    CHECK(std::abs(body.pos[0] - 1) < 0.01);

    // Home: held, it follows the hand; let go, it goes back to the control's default, with or without a tension of its own
    for (const double tension : {0., 120.}) {
        Control pad = made(Kind::Pad);
        pad.min = 0, pad.max = 10, pad.def = 5;
        static_cast<pxs::core::physics::Settings &>(pad.physics) = pxs::core::physics::swinging(0.8);
        pad.physics.tension = tension;
        pad.physics.home = true;
        const Control again = Control::fromJson(pad.toJson());
        CHECK(again.physics.home && again.physics == pad.physics);
        motion::Body thrown;
        thrown.pos = {0.5, 0.5}, thrown.vel = {0, 0}, thrown.target = {1, 0}, thrown.held = true;
        for (int i = 0; i < 400; ++i) motion::step(pad, thrown, 0.016);
        CHECK(std::abs(thrown.pos[0] - 1) < 0.01 && std::abs(thrown.pos[1]) < 0.01);
        thrown.held = false;
        moving = true;
        double lowest = 1;
        for (int i = 0; i < 1000 && moving; ++i) moving = motion::step(pad, thrown, 0.016), lowest = std::min(lowest, thrown.pos[0]);
        CHECK(!moving && std::abs(thrown.pos[0] - 0.5) < 0.01 && std::abs(thrown.pos[1] - 0.5) < 0.01);
        CHECK(lowest < 0.45); // it swung past it
    }
}

} // namespace

int main()
{
    roundTrips();
    readsWithinBounds();
    textIsCut();
    ids();
    props();
    helpers();
    wire();
    filters();
    aFilterNameIsCutBetweenCharacters();
    catalog();
    runner();
    bodies();
    return pxs_test::finish("controls");
}
