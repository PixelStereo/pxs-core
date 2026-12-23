// The list of controls and what is done to it, and the views of a parameter, against a fake ParameterSource.
#include <pxs/core/controls/list.h>

#include "check.h"

#include <algorithm>
#include <cmath>
#include <map>

using namespace pxs::core::controls;
using pxs::core::Value;
using Kind = Control::Kind;

namespace {

std::string keyOf(const std::string &name, const std::vector<std::string> &taken, int index)
{
    std::string k = name;
    for (char &ch : k) ch = ch == ' ' ? '_' : static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (k.empty()) k = "p" + std::to_string(index);
    const auto has = [&](const std::string &s) { return std::find(taken.begin(), taken.end(), s) != taken.end(); };
    std::string u = k;
    for (int n = 2; has(u); ++n) u = k + "_" + std::to_string(n);
    return u;
}

struct Fake : ParameterSource {
    std::map<std::string, ParamInfo> infos;
    std::map<std::string, Value> values;
    std::vector<std::string> touchedPaths;
    bool info(std::uint64_t, const std::string &path, ParamInfo *out) const override
    {
        const auto it = infos.find(path);
        if (it == infos.end()) return false;
        *out = it->second;
        return true;
    }
    Value value(std::uint64_t, const std::string &path) const override
    {
        const auto it = values.find(path);
        return it == values.end() ? Value() : it->second;
    }
    bool setNumber(std::uint64_t, const std::string &path, double v) override
    {
        if (!values.count(path)) return false;
        values[path] = Value(v);
        return true;
    }
    bool setValue(std::uint64_t, const std::string &path, const Value &v) override
    {
        if (!values.count(path)) return false;
        values[path] = v;
        return true;
    }
    void touched(std::uint64_t, const std::string &path) override { touchedPaths.push_back(path); }
    double number(const std::string &path) { return values[path].number().value_or(-1e300); }
    bool contains(const std::string &path) const { return std::find(touchedPaths.begin(), touchedPaths.end(), path) != touchedPaths.end(); }
};

bool has(const std::vector<std::string> &list, const std::string &s)
{
    return std::find(list.begin(), list.end(), s) != list.end();
}

void listEdits()
{
    std::vector<Control> list;
    std::uint64_t next = 1;
    Control s;
    s.name = "Gain";
    s.min = 0;
    s.max = 10;
    s.value = 50;
    const std::uint64_t a = add(list, next, s, keyOf);
    const std::uint64_t b = add(list, next, s, keyOf);
    CHECK(a == 1 && b == 2);
    CHECK(list[0].key == "gain" && list[1].key == "gain_2");
    CHECK(list[0].value == 10); // a new value is clamped
    { // a minimum typed above the maximum: the range made of it, and a step that fits in it, as when it is read back from a file
        std::vector<Control> one;
        std::uint64_t first = 1;
        Control c;
        c.step = 0.5;
        const auto id = add(one, first, c, keyOf);
        c = one[0];
        c.applyProps(R"({"min":6,"step":4})");
        CHECK(update(one, id, c, keyOf).found);
        CHECK(one[0].min == 6 && one[0].max == 7 && one[0].step == 1);
        CHECK(Control::fromJson(one[0].toJson()).toJson() == one[0].toJson());
    }
    {                           // a range without width, a default outside it: the same as a change would make of them
        Control flat;
        flat.name = "Flat";
        flat.min = 5;
        flat.max = 5;
        flat.def = 99;
        const std::uint64_t id = add(list, next, flat, keyOf);
        const auto made = std::find_if(list.begin(), list.end(), [id](const Control &c) { return c.id == id; });
        CHECK(made != list.end() && made->max > made->min && made->def >= made->min && made->def <= made->max);
        list.erase(made);
    }
    { // a name of spaces is the kind's name
        Control blank;
        blank.name = "  \t ";
        const std::uint64_t id = add(list, next, blank, keyOf);
        CHECK(find(list, id)->name == "Slider");
        remove(list, id);
    }

    Control g;
    g.kind = Kind::Group;
    g.name = "Page";
    const std::uint64_t gid = add(list, next, g, keyOf);
    Control child = list[0];
    child.group = gid;
    CHECK(update(list, a, child, keyOf).found && list[0].group == gid);
    Control cycle = list[2];
    cycle.group = a; // a group inside a non-group: refused
    update(list, gid, cycle, keyOf);
    CHECK(list[2].group == 0);

    { // two groups cannot hold each other: the one that would close the loop goes to the page
        Control g2;
        g2.kind = Kind::Group;
        g2.name = "Inner";
        const std::uint64_t g2id = add(list, next, g2, keyOf);
        Control inner = *find(list, g2id);
        inner.group = gid;
        update(list, g2id, inner, keyOf);
        CHECK(find(list, g2id)->group == gid);
        Control outer = *find(list, gid);
        outer.group = g2id;
        update(list, gid, outer, keyOf);
        CHECK(find(list, gid)->group == 0 && find(list, g2id)->group == gid);
        remove(list, g2id);
    }

    // Renaming changes the key and says so
    Control renamed = list[0];
    renamed.name = "Level";
    const Updated u = update(list, a, renamed, keyOf);
    CHECK(u.keyChanged && u.oldKey == "gain" && u.newKey == "level" && list[0].key == "level");

    // Moving and removing
    CHECK(move(list, gid, 0) && list[0].id == gid);
    CHECK(remove(list, gid) && find(list, a)->group == 0);
    CHECK(!remove(list, 999));

    // Layouts are kept on the grid
    std::unordered_map<std::uint64_t, std::array<int, 4>> places;
    places[a] = {50, -3, 99, 0};
    CHECK(setLayouts(list, places));
    const Control *p = find(list, a);
    CHECK(p->gw == Control::kGridColumns && p->gx == 0 && p->gh == 1 && p->gy == 0);
    CHECK(!setLayouts(list, places)); // the same layout again changes nothing

    // The list is full at kMaxControls
    std::vector<Control> full;
    std::uint64_t ids = 1;
    for (int i = 0; i < kMaxControls; ++i) CHECK(add(full, ids, s, keyOf) != 0);
    CHECK(add(full, ids, s, keyOf) == 0 && static_cast<int>(full.size()) == kMaxControls);
}

void setValues()
{
    std::vector<Control> list;
    std::uint64_t next = 1;
    Control s;
    s.min = 0;
    s.max = 10;
    const std::uint64_t a = add(list, next, s, keyOf);
    std::vector<std::string> fed;
    const Feed feed = [&](const std::string &addr, double v) { fed.push_back(addr + "=" + std::to_string(static_cast<int>(v * 100))); };
    CHECK(setValue(list, a, 3, feed) && fed == std::vector<std::string>{"=300"});
    CHECK(setValue(list, a, 3, feed) && fed.size() == 1); // the same value is not fed twice
    CHECK(!setValue(list, a, std::nan(""), feed));
    Control pad;
    pad.kind = Kind::Pad;
    pad.min = 0;
    pad.max = 1;
    const std::uint64_t pid = add(list, next, pad, keyOf);
    fed.clear();
    CHECK(setPoint(list, pid, 0.25, 2, feed) && fed == (std::vector<std::string>{"x=25", "y=100"}));
    Control multi;
    multi.kind = Kind::Multi;
    multi.count = 3;
    const std::uint64_t mid = add(list, next, multi, keyOf);
    fed.clear();
    CHECK(setMulti(list, mid, {0.5, 0.5}, feed) && fed.size() == 2 && fed[0].rfind("1=", 0) == 0);
    Control pts;
    pts.kind = Kind::Points;
    pts.count = 2;
    const std::uint64_t qid = add(list, next, pts, keyOf);
    fed.clear();
    CHECK(setPoints(list, qid, {0.1, 0.2, 0.3, 0.4}, feed) && has(fed, "p2/y=40"));
    Control adsr;
    adsr.kind = Kind::Adsr;
    const std::uint64_t sid = add(list, next, adsr, keyOf);
    fed.clear();
    CHECK(setAdsr(list, sid, {0.1, 0.2, 5, 0.4}, feed) && has(fed, "sustain=100")); // sustain is at most 1
    CHECK(!setValue(list, sid + 100, 1, feed));
    Control color;
    color.kind = Kind::Color;
    color.rgb = {0, 0, 0};
    fed.clear();
    CHECK(setColor(color, 0.5, 2, std::nan(""), feed) && color.rgb[1] == 1 && color.rgb[2] == 0); // clamped; a NaN leaves its channel
    CHECK(has(fed, "r=50") && has(fed, "g=100") && fed.size() == 2);
}

void views()
{
    Fake fake;
    ParamInfo gain;
    gain.path = "gain";
    gain.label = "Audio › Gain (dB)";
    gain.min = -60;
    gain.max = 6;
    gain.defaultValue = Value(0);
    fake.infos["gain"] = gain;
    fake.values["gain"] = Value(-12.0);
    ParamInfo on;
    on.path = "on";
    on.type = ParamInfo::Type::Bool;
    fake.infos["on"] = on;
    fake.values["on"] = Value(true);
    ParamInfo mode;
    mode.path = "mode";
    mode.type = ParamInfo::Type::Choice;
    mode.choices = {"a", "b", "c"};
    fake.infos["mode"] = mode;
    fake.values["mode"] = Value("b");
    ParamInfo ro;
    ro.path = "ro";
    ro.access = ParamInfo::Read;
    fake.infos["ro"] = ro;
    ParamInfo rgb;
    rgb.path = "tint/r";
    rgb.label = "Look › Tint R";
    rgb.colorComponent = 0;
    fake.infos["tint/r"] = rgb;
    for (const char *k : {"tint/r", "tint/g", "tint/b"}) fake.values[k] = Value(0.5);

    const auto slider = forParameter(fake, 7, "gain", 0);
    CHECK(slider && slider->kind == Kind::Slider && slider->boundScope == 7 && slider->boundParam == "gain");
    CHECK(slider && slider->min == -60 && slider->value == -12 && slider->unit == " dB");
    CHECK(forParameter(fake, 0, "on", 0)->kind == Kind::Toggle && forParameter(fake, 0, "on", 0)->value == 1);
    { // a switch that holds a number (OSC says a switch as an integer): on when it is not 0
        fake.values["on"] = Value(0);
        CHECK(forParameter(fake, 0, "on", 0)->value == 0);
        fake.values["on"] = Value(1);
        CHECK(forParameter(fake, 0, "on", 0)->value == 1);
        fake.values["on"] = Value(true);
    }
    const auto choice = forParameter(fake, 0, "mode", 0);
    CHECK(choice && choice->kind == Kind::Choice && choice->value == 1);
    {
        const auto readOnlyView = forParameter(fake, 0, "ro", 0);
        CHECK(readOnlyView && readOnlyView->widget == "meter" && readOnlyView->boundParam == "ro" && readOnlyView->readOnly); // a meter
    }
    CHECK(!forParameter(fake, 0, "nope", 0));
    const auto color = forParameter(fake, 0, "tint/r", 0);
    CHECK(color && color->kind == Kind::Color && color->boundParam == "tint" && color->name == "Tint");

    Control view = *slider;
    fake.values["gain"] = Value(3.0);
    fillBound(view, fake);
    CHECK(view.value == 3); // a view shows the parameter now
    CHECK(setBound(view, fake, 4.5) && fake.number("gain") == 4.5 && fake.touchedPaths == std::vector<std::string>{"gain"});
    const Control &cview = *choice;
    CHECK(setBound(cview, fake, 2) && fake.values["mode"] == Value("c"));  // a choice view sets by index
    CHECK(setBound(cview, fake, 99) && fake.values["mode"] == Value("c")); // an index past the end is the last
    { // a choice that has no choices yet (a namespace not read): nothing is set, and nothing is asked of an empty range
        ParamInfo none;
        none.path = "none";
        none.type = ParamInfo::Type::Choice;
        fake.infos["none"] = none;
        fake.values["none"] = Value("");
        Control empty = cview;
        empty.boundParam = "none";
        CHECK(!setBound(empty, fake, 1) && fake.values["none"] == Value(""));
    }
    CHECK(setBoundColor(*color, fake, 0.1, 2, 0.3) && fake.number("tint/g") == 1); // a color view sets its channels, clamped
    Control rview = *slider;
    rview.boundParam = "ro";
    CHECK(!setBound(rview, fake, 1)); // a read-only parameter is not set

    { // words: bounded, and only into a text that can be written
        ParamInfo words;
        words.path = "label";
        words.type = ParamInfo::Type::Text;
        fake.infos["label"] = words;
        fake.values["label"] = Value("old");
        const auto text = forParameter(fake, 0, "label", 0);
        CHECK(text && text->kind == Kind::Text && text->text == "old");
        CHECK(setBoundText(*text, fake, std::string(5000, 'x')) && fake.values["label"].text().size() == Control::kTextMax);
        CHECK(!setBoundText(view, fake, "x")); // a slider has no words
    }
    { // a pad on two numbers: each axis in its parameter's own range
        ParamInfo px, py;
        px.path = "x", px.min = 0, px.max = 200;
        py.path = "y", py.min = -1, py.max = 1;
        fake.infos["x"] = px, fake.infos["y"] = py;
        fake.values["x"] = Value(100.0), fake.values["y"] = Value(0.0);
        const auto pad = forParameters(fake, 0, "x", "y", 0);
        CHECK(pad && pad->kind == Kind::Points && pad->balls.size() == 1 && pad->points.size() == 1);
        CHECK(pad && pad->points[0][0] == 100 && pad->points[0][1] == 0);
        CHECK(!forParameters(fake, 0, "x", "x", 0)); // not the same one twice
        CHECK(pad && setBoundPoints(*pad, fake, {150, 0.5}) && fake.number("x") == 150 && fake.number("y") == 0.5);
        Control flat;
        flat.kind = Kind::Pad;
        flat.boundParam = "x", flat.boundParam2 = "y";
        CHECK(setBoundPoint(flat, fake, 0.5, 1) && fake.number("x") == 100 && fake.number("y") == 1);
    }
}

void physicsViews()
{
    Control target;
    target.id = 5, target.name = "Ball pad", target.kind = Kind::Points, target.count = 2;
    target.balls = {Ball{}, Ball{}};
    target.balls[1].physics.friction = 7;
    target.points = {{0.5, 0.5}, {0.5, 0.5}};
    CHECK(!forPhysics(target, "nonsense") && !forPhysics(target, "3.friction") && !forPhysics(target, "x.friction"));
    const auto frictionView = forPhysics(target, "2.friction");
    CHECK(frictionView && frictionView->physTarget == 5 && frictionView->max == 30 && frictionView->value == 7 &&
          frictionView->name.find("ball 2") != std::string::npos && frictionView->name[0] == 'F');
    std::vector<Control> views{target, *frictionView};
    views[1].id = 6;
    fillPhysics(views);
    CHECK(views[1].value == 7);
    CHECK(setPhysics(views, 6, 12.5) && views[0].balls[1].physics.friction == 12.5 && views[0].balls[0].physics.friction == 5);
    CHECK(setPhysics(views, 6, 1e9) && views[0].balls[1].physics.friction == 30); // within the setting's range
    const Control again = Control::fromJson(views[1].toJson());
    CHECK(again.physTarget == 5 && again.physKey == "2.friction");
}

void macros()
{
    Fake f;
    const auto addParam = [&](const std::string &path, ParamInfo::Type type, double lo, double hi) {
        ParamInfo i;
        i.type = type;
        i.min = lo;
        i.max = hi;
        f.infos[path] = i;
        f.values[path] = Value(0.0);
    };
    addParam("/a", ParamInfo::Type::Float, 0, 100);
    addParam("/b", ParamInfo::Type::Int, 0, 255);
    addParam("/c", ParamInfo::Type::Bool, 0, 1);
    addParam("/d", ParamInfo::Type::Float, 0, 1);
    Control m;
    m.kind = Kind::Slider;
    m.min = 0;
    m.max = 1;
    m.targets = {{1, "/a", 0, 100, 1, 0, {}},
                 {1, "/b", 255, 0, 1, 0, {}},
                 {1, "/c", 0, 1, 1, 0, {}},
                 {1, "/d", 0, 1, 2, 0, {}},
                 {1, "/gone", 0, 1, 1, 0, {}}};
    CHECK(m.macro() && !m.bound()); // a macro is not a view
    CHECK(setTargets(m, f, 0.5));   // a value goes to the targets there are
    CHECK(std::abs(f.number("/a") - 50) < 1e-9);
    CHECK(std::abs(f.number("/b") - 127.5) < 1e-9);  // an inverted range
    CHECK(f.values["/c"] == Value(true));            // a switch from 0.5
    CHECK(std::abs(f.number("/d") - 0.25) < 1e-9);   // a curve of its own
    CHECK(f.contains("/a") && !f.contains("/gone")); // what took is told
    const Control back = Control::fromJson(m.toJson());
    CHECK(back.targets.size() == 5 && back.targets[1].outMin == 255 && back.targets[3].curve == 2);
    Control scene;
    scene.kind = Kind::Button;
    scene.targets = {{1, "/a", 20, 80, 1, 0, {}}};
    f.values["/a"] = Value(0.0);
    CHECK(setTargets(scene, f, 1, 0, false) && f.number("/a") == 80);  // a button sends its high value when pressed
    CHECK(!setTargets(scene, f, 0, 0, false) && f.number("/a") == 80); // a scene button sends nothing when let go
    CHECK(setTargets(scene, f, 0, 0, true) && f.number("/a") == 20);   // a hold button sends its low value when let go
    Control padMacro;
    padMacro.kind = Kind::Pad;
    padMacro.targets = {{1, "/a", 0, 100, 1, 0, {}}, {1, "/d", 0, 1, 1, 1, {}}};
    f.values["/a"] = Value(0.0);
    f.values["/d"] = Value(0.0);
    setTargets(padMacro, f, 0.4, 0);
    CHECK(std::abs(f.number("/a") - 40) < 1e-9 && f.number("/d") == 0.0); // a pad's X goes to the X targets only
    // A macro whose feedback is a target: its value is what the target holds, through the way back of its range and curve
    Control fb;
    fb.kind = Kind::Slider;
    fb.min = 0;
    fb.max = 10;
    fb.targets = {{1, "/a", 0, 100, 1, 0, {}}};
    fb.feedback = 0;
    f.values["/a"] = Value(25.0);
    fillFeedback(fb, f);
    CHECK(std::abs(fb.value - 2.5) < 1e-9);
    fb.targets[0].curve = 2; // sent as n squared, so what comes back is its square root: 25 of 100 is 0.25, shown at 0.5 of the range
    fillFeedback(fb, f);
    CHECK(std::abs(fb.value - 5.0) < 1e-9);
    fb.targets[0].curve = 1;
    f.values["/a"] = Value(25.0);
    fillFeedback(fb, f);
    f.values["/a"] = Value("words"); // no number to show: the value stays
    fillFeedback(fb, f);
    CHECK(std::abs(fb.value - 2.5) < 1e-9);
}

} // namespace

int main()
{
    listEdits();
    setValues();
    views();
    physicsViews();
    macros();
    return pxs_test::finish("controls_list");
}
