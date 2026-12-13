#include <pxs/core/tree/bind.h>
#include "check.h"

using namespace pxs::core;
using namespace pxs::core::tree;

namespace {
using Change = Tree::Change;
using Log = std::vector<std::pair<std::string, Change>>;

struct Cursor {
    float angle{};
    Vec2 position{};
    Vec3 point{};
    Vec4 color{};
    static void describe(Builder<Cursor> &b)
    {
        b.field("point", &Cursor::point).range(-10, 10);
        b.field("color", &Cursor::color).byDefault(Vec4{255, 0, 0, 255});
        b.field("angle", &Cursor::angle);
        b.field("position", &Cursor::position).range(-500, 500).byDefault(Vec2{-20, 40}).unit = "distance.m";
    }
};

void positions()
{
    Tree t;
    Cursor cursor;
    auto binding = tree::bind(t, "/cursor", cursor);
    CHECK(binding);
    auto *node = t.find("/cursor/position");
    CHECK(node && node->type == "ff" && node->range.size() == 2 && node->unit.size() == 2);
    CHECK(t.write("/cursor/angle", {90.f}) == WriteResult::Changed && cursor.angle == 90.f);
    CHECK(t.write("/cursor/point", {Vec3{-12, 4, 8}}) == WriteResult::Changed);
    CHECK(cursor.point == Vec3({-10, 4, 8}));
    CHECK(t.write("/cursor/color", {42.f, 0.f, 30.f, 255.f}) == WriteResult::Changed);
    CHECK(t.reset("/cursor/color") && cursor.color == Vec4({255, 0, 0, 255}));
    int events = 0;
    t.addObserver([&](const Node &, const ValueList &) { ++events; });
    CHECK(t.write("/cursor/position", {125.f, -80.f}) == WriteResult::Changed);
    CHECK(t.write("/cursor/position", {Vec2{125, -80}}) == WriteResult::Unchanged);
    CHECK(t.write("/cursor/position", {42.f}) == WriteResult::Rejected);
    CHECK(t.write("/cursor/position", {42.f, "1"}) == WriteResult::Rejected);
    CHECK(t.write("/cursor/position", {42.f, std::numeric_limits<float>::infinity()}) == WriteResult::Rejected);
    CHECK(events == 1 && cursor.position[0] == 125 && cursor.position[1] == -80);
    CHECK(t.write("/cursor/position", {-600.f, 750.f}) == WriteResult::Changed);
    CHECK(cursor.position[0] == -500 && cursor.position[1] == 500);
    CHECK(t.reset("/cursor/position"));
    CHECK(cursor.position[0] == -20 && cursor.position[1] == 40);
    Declaration screen("/screen");
    Builder<Cursor> xy(screen, screen.path(), cursor);
    xy.field("xy", &Cursor::position).domains({{0, 1920, "px"}, {0, 1080, "px"}});
    auto mounted = std::move(screen).mount(t);
    CHECK(mounted);
    CHECK(t.write("/screen/xy", {1900.f, 1400.f}) == WriteResult::Changed);
    CHECK(cursor.position[0] == 1900 && cursor.position[1] == 1080);
    Declaration d("/invalid");
    Builder<Cursor> builder(d, d.path(), cursor);
    builder.field("position", &Cursor::position).range(-100, 100).byDefault(Vec2{0, 101});
    auto bad = std::move(d).mount(t);
    CHECK(!bad && !t.find("/invalid"));
}

void observers()
{
    Tree t;
    int first = 0, once = 0, late = 0;
    Log log;
    const int firstId = t.addStructureObserver([&](const auto &, Change) { ++first; });
    int id = 0;
    id = t.addStructureObserver([&](const auto &, Change) {
        ++once;
        t.removeStructureObserver(id);
        t.addStructureObserver([&](const auto &, Change) { ++late; });
    });
    t.addStructureObserver([&](const auto &path, Change c) { log.emplace_back(path, c); });
    t.add("/a/b");
    CHECK(once == 1 && late == 0 && first == 1);
    t.removeStructureObserver(firstId);
    t.addSignal("/a/b");
    t.remove("/a/b");
    CHECK(!t.metadataChanged("/a/b"));
    t.clear();
    CHECK(once == 1 && late == 3 && first == 1);
    CHECK((log == Log{{"/a", Change::Added}, {"/a/b", Change::Updated}, {"/a/b", Change::Removed}, {"/", Change::Cleared}}));
}

void batches()
{
    Tree t;
    t.add("/a");
    Log log;
    t.addStructureObserver([&](const auto &path, Change c) {
        log.emplace_back(path, c);
        if (path == "/a/fx") {
            CHECK(t.find("/a/fx/mix")->range.size() == 1);
            CHECK(t.find("/a/fx/go")->kind() == Kind::Action);
        }
        if (c == Change::Cleared) CHECK(t.find("/rebuilt"));
    });
    {
        auto outer = t.beginUpdate();
        t.add("/a/tmp/x");
        t.remove("/a/tmp");
        t.add("/a/fx2");
        {
            auto inner = t.beginUpdate();
            t.add("/a/fx/mix").range.resize(1);
            t.addAction("/a/fx/go", "N", [](const auto &) { return true; });
        }
        CHECK(log.empty());
    }
    CHECK((log == Log{{"/a/fx", Change::Added}, {"/a/fx2", Change::Added}}));
    {
        auto group = t.beginUpdate();
        t.remove("/a/fx2");
        t.add("/a/fx2/new");
    }
    CHECK((log.back() == Log::value_type{"/a/fx2", Change::Updated}));
    {
        auto group = t.beginUpdate();
        t.remove("/a");
        t.clear();
        t.add("/rebuilt");
    }
    CHECK(log.size() == 4 && log.back().second == Change::Cleared);
}

struct Options {
    bool mute = false;
    std::string mode = "a";
    static void describe(auto &b)
    {
        b.field("mute", &Options::mute);
        b.field("mode", &Options::mode).choices({"a", "b"}).byDefault("a");
    }
};
struct Base {
    int index = 0;
    static void describe(auto &b) { b.field("slot", &Base::index); }
};
struct Strip : Base {
    float gain = 0;
    Options options;
    int calls = 0;
    static void describe(auto &b)
    {
        b.template base<Base>();
        b.child("options", &Strip::options);
        auto &gainField = b.field("level", &Strip::gain).range(0, 1).step(0.01).byDefault(0.5f);
        gainField.animate = true;
        b.property("percent", [](Strip &s) { return s.gain * 100; }, [](Strip &s, float value) {
            if (value < 0 || value > 100) return false;
            s.gain = value / 100;
            return true;
        });
        b.action("go", [](Strip &s, const ValueList &) { ++s.calls; return true; });
        b.signal("peak", "f");
    }
};

void invariants()
{
    Tree t;
    t.addSignal("/s", "i");
    CHECK(t.fireIfChanged("/s", {1}));
    CHECK(t.fire("/s", {2}));
    CHECK(t.fireIfChanged("/s", {1}));
    CHECK(!t.fireIfChanged("/s", {1}));
    t.addAction("/s", "N", [](const auto &) { return true; });
    t.addSignal("/s", "i");
    CHECK(t.fireIfChanged("/s", {1}));
    t.setLockedPaths({"/s", "/future"});
    t.setLockedPaths({});
    CHECK(!t.add("/future").locked && t.lockedPaths().empty());

    for (const auto &v : ValueList{2.f, "invalid", "0.5", true, std::numeric_limits<double>::infinity()}) {
        Declaration invalid("/invalid");
        auto &e = invalid.add("/invalid/x", Kind::Parameter, "f").range(0, 1).byDefault(v);
        e.get = [] { return ValueList{0.f}; };
        CHECK(!std::move(invalid).mount(t) && !t.find("/invalid"));
    }
    float x = 0;
    Declaration valid("/valid");
    auto &e = valid.add("/valid/x", Kind::Parameter, "f").range(0, 1).byDefault(0.5f);
    e.get = [&] { return ValueList{x}; };
    e.set = [&](const ValueList &v) {
        x = float(*v[0].number());
        t.changed("/valid/x");
        return true;
    };
    auto handle = std::move(valid).mount(t);
    int events = 0;
    t.addObserver([&](const auto &, const auto &) { ++events; });
    CHECK(handle && t.reset("/valid/x") && events == 1 && x == 0.5f);
}

void bindings()
{
    Tree t;
    int count = 0;
    t.addObserver([&, calls = 0](const Node &, const ValueList &) mutable {
        if (!calls) t.addObserver([](const Node &, const ValueList &) {});
        count = ++calls;
    });
    t.add("/probe");
    t.setLocked("/probe", true);
    t.setLocked("/probe", false);
    CHECK(count == 2); // a subscription change inside a callback preserves its state
    Strip strip;
    int changes = 0;
    t.addObserver([&](const Node &, const ValueList &) { ++changes; });
    auto handle = tree::bind(t, "/mix/42", strip);
    CHECK(handle && t.find("/mix/42/level")->animatable());
    CHECK(t.write("/mix/42/level", {2.f}) == WriteResult::Changed);
    CHECK(t.write("/mix/42/level", {1.f}) == WriteResult::Unchanged);
    CHECK(t.write("/mix/42/percent", {-1}) == WriteResult::Rejected);
    CHECK(strip.gain == 1 && changes == 1);
    CHECK(t.find("/mix/42/level")->step == 0.01);
    CHECK(t.write("/mix/42/options/mode", {"z"}) == WriteResult::Rejected);
    CHECK(t.write("/mix/42/options/mode", {"b"}) == WriteResult::Changed);
    CHECK(t.reset("/mix/42/options/mode") && strip.options.mode == "a");
    CHECK(t.reset("/mix/42/level") && strip.gain == 0.5f);
    CHECK(t.write("/mix/42/percent", {25}) == WriteResult::Changed && strip.gain == 0.25f);
    CHECK(t.write("/mix/42/slot", {4}) == WriteResult::Changed && strip.index == 4);
    CHECK(t.write("/mix/42/options/mute", {true}) == WriteResult::Changed && strip.options.mute);
    CHECK(t.write("/mix/42/go", {}) == WriteResult::Changed && strip.calls == 1);
    CHECK(t.fire("/mix/42/peak", {1.f}));
    CHECK(!tree::bind(t, "/mix/42", strip));
    Strip child;
    auto absent = handle.queuedWrite("child/level", {0.5f});
    auto nested = tree::bind(t, "/mix/42/child", child);
    CHECK(absent() == WriteResult::Rejected);
    auto stale = handle.queuedWrite("child/level", {0.75f});
    CHECK(stale() == WriteResult::Changed && child.gain == 0.75f);
    nested.reset();
    Strip next;
    auto current = tree::bind(t, "/mix/42/child", next);
    CHECK(current && stale() == WriteResult::Rejected && next.gain == 0);
    auto retyped = handle.queuedWrite("child/level", {1.f});
    t.addAction("/mix/42/child/level", "f", [](const auto &) { return true; });
    CHECK(retyped() == WriteResult::Rejected);
    auto queued = handle.queuedWrite("level", {0.f});
    t.remove("/mix/42");
    CHECK(!handle);
    {
        auto replacement = tree::bind(t, "/mix/42", strip);
        handle.reset();
        CHECK(queued() == WriteResult::Rejected && strip.gain == 0.25f);
        CHECK(replacement && t.find("/mix/42"));
    }
    CHECK(!t.find("/mix/42"));
    auto orphan = [&] {
        Tree shorter;
        return tree::bind(shorter, "/temp", strip);
    }();
    CHECK(!orphan);
    Declaration runtime("/shader");
    auto &gain = runtime.add("/shader/gain", Kind::Parameter, "f");
    gain.get = [&] { return ValueList{strip.gain}; };
    auto shader = std::move(runtime).mount(t);
    CHECK(shader && t.find("/shader/gain")->access == 1);
    CHECK(t.write("/shader/gain", {1.f}) == WriteResult::Rejected);
    Declaration d("/bad");
    d.add("/bad/x", Kind::Signal, "i");
    d.add("/bad/x", Kind::Signal, "i");
    auto failed = std::move(d).mount(t);
    CHECK(!failed && failed.error().find("/bad/x") != std::string::npos && !t.find("/bad"));
}
} // namespace

int main()
{
    positions();
    observers();
    batches();
    invariants();
    bindings();
    return pxs_test::finish("tree_model");
}
