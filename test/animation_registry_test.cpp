// The animations of the parameters of a tree: kept in a registry, written into the tree, carried by a preset (with the optional rewind),
// and the order of who writes
#include <pxs/core/animation/registry.h>

#include "check.h"

#include <array>
#include <cmath>
#include <map>

using namespace pxs::core;
using namespace pxs::core::animation;
using Type = tree::ParamInfo::Type;

namespace {

bool near(double a, double b, double eps = 1e-9) { return std::abs(a - b) <= eps; }

struct Show {
    tree::Tree tree;
    double level = 0.25, other = 0;
    int levelWrites = 0;
    Show()
    {
        auto p = std::make_unique<tree::Parameter>("level", "level", Type::Float);
        p->range(0, 10).bind([this] { return Value(level); }, [this](const Value &v) { level = v.number().value_or(0); ++levelWrites; });
        tree.add("/level", std::move(p));
        auto q = std::make_unique<tree::Parameter>("other", "other", Type::Float);
        q->range(0, 10).bind([this] { return Value(other); }, [this](const Value &v) { other = v.number().value_or(0); });
        tree.add("/other", std::move(q));
    }
};

timeline::Key key(double t, double v)
{
    timeline::Key k;
    k.t = t;
    k.v = v;
    return k;
}

// A ramp 0 → 4 over 4 seconds, playing
Animation ramp()
{
    Animation a;
    a.duration = 4;
    a.loop = timeline::Loop::Loop;
    a.state = timeline::State::Playing;
    Track t;
    t.keys = {key(0, 0), key(4, 4)};
    t.keys[0].curve = 0;
    a.tracks.push_back(t);
    return a;
}

void writesIntoTheTree()
{
    Show show;
    Registry registry;
    TreeSink sink(show.tree);
    CHECK(registry.set("/level", ramp()));
    registry.step(0, sink); // made: its first values now
    CHECK(near(show.level, 0));
    registry.step(1, sink);
    CHECK(near(show.level, 1));
    registry.step(2, sink);
    CHECK(near(show.level, 3));
    // A locked node is written by none
    show.tree.setLocked("/level", true);
    registry.step(0.5, sink);
    CHECK(near(show.level, 3));
    show.tree.setLocked("/level", false);
    // A number out of the range of its parameter is held within it
    Animation big = ramp();
    big.tracks[0].keys[1].v = 100;
    CHECK(registry.set("/other", big));
    registry.step(1, sink);
    CHECK(show.other <= 10 && show.other > 0);
    // More than one track is not the animation of one parameter
    Animation two = ramp();
    two.tracks.push_back(two.tracks[0]);
    CHECK(!registry.set("/level", two));
    CHECK(registry.remove("/other") && !registry.find("/other"));
}

// A value written by the registry reaches the application, which may remove animations (this one and the next) from where it is called:
// the registry goes on with those that are left
void anAnimationRemovedWhileItWrites()
{
    for (const bool starting : {true, false}) {
        Show show;
        Registry registry;
        TreeSink sink(show.tree);
        CHECK(registry.set("/level", ramp()));
        CHECK(registry.set("/other", ramp()));
        if (!starting) registry.step(0, sink); // both are running: the next steps advance them
        int calls = 0;
        auto p = std::make_unique<tree::Parameter>("level", "level", Type::Float);
        p->range(0, 10).bind([&] { return Value(show.level); }, [&](const Value &v) {
            show.level = v.number().value_or(0);
            ++calls;
            registry.remove("/level");
            registry.remove("/other");
        });
        show.tree.add("/level", std::move(p));
        CHECK(registry.set("/level", ramp())); // again, with the writing parameter
        CHECK(registry.set("/other", ramp()));
        registry.step(starting ? 0 : 1, sink);
        registry.step(1, sink);
        CHECK(calls >= 1);
        CHECK(!registry.find("/level") && !registry.find("/other"));
    }
}

// The same from the write of a command (a Play, a Seek): it too walks the animation while the application is called
void anAnimationRemovedWhileACommandWrites()
{
    Show show;
    Registry registry;
    TreeSink sink(show.tree);
    int calls = 0;
    auto p = std::make_unique<tree::Parameter>("level", "level", Type::Float);
    p->range(0, 10).bind([&] { return Value(show.level); }, [&](const Value &v) {
        show.level = v.number().value_or(0);
        ++calls;
        registry.remove("/level");
    });
    show.tree.add("/level", std::move(p));
    Animation stopped = ramp();
    stopped.state = timeline::State::Stopped;
    CHECK(registry.set("/level", stopped));
    registry.control("/level", timeline::Action::Play, 0, timeline::Loop::Loop, 0, sink);
    CHECK(calls >= 1);
    CHECK(!registry.find("/level"));
}

// A step asked from the write of a step does nothing: the animations move once, the same writes as without it
void aStepFromTheWriteDoesNotRecurse()
{
    int writes[2] = {0, 0};
    for (const bool nested : {false, true}) {
        Show show;
        Registry registry;
        TreeSink sink(show.tree);
        CHECK(registry.set("/level", ramp()));
        int &calls = writes[nested];
        auto p = std::make_unique<tree::Parameter>("level", "level", Type::Float);
        p->range(0, 10).bind([&] { return Value(show.level); }, [&](const Value &v) {
            show.level = v.number().value_or(0);
            ++calls;
            if (nested) registry.step(1, sink);
        });
        show.tree.add("/level", std::move(p));
        registry.step(0, sink);
        registry.step(0.5, sink);
    }
    CHECK(writes[0] > 0);
    CHECK_EQ(writes[1], writes[0]);
}

// What the application asks from the write is accepted, answered at once, and made when the step is over: the step walks what it began with
void whatIsAskedWhileItStepsWaits()
{
    Show show;
    Registry registry;
    TreeSink sink(show.tree);
    CHECK(registry.set("/level", ramp()));
    Animation playing = *registry.find("/level");
    playing.state = timeline::State::Playing;
    CHECK(registry.set("/level", playing));
    bool answered = false, seen = true, unknown = true, invalid = true;
    auto p = std::make_unique<tree::Parameter>("level", "level", Type::Float);
    p->range(0, 10).bind([&] { return Value(show.level); }, [&](const Value &v) {
        show.level = v.number().value_or(0);
        if (answered) return;
        answered = registry.set("/added", ramp()) && registry.remove("/level");
        seen = registry.find("/added") != nullptr || registry.find("/level") == nullptr; // not yet: it waits for the end
        unknown = registry.remove("/nowhere");
        invalid = registry.setAnimationJson("/x", "{", false);
    });
    show.tree.add("/level", std::move(p));
    registry.step(0, sink);
    registry.step(0.5, sink);
    CHECK(answered && !seen && !unknown && !invalid);
    CHECK(registry.find("/added") != nullptr && registry.find("/level") == nullptr); // made, in the order asked
}

// An oscillator whose numbers are finite but huge gives an infinite value: what reaches the tree stays within the range of its parameter
void hugeNumbersStayInRange()
{
    Show show;
    Registry registry;
    TreeSink sink(show.tree);
    CHECK(registry.setAnimationJson("/level", R"({"id": 1, "name": "x", "duration": 4, "loop": "loop", "tracks": [{"path": "level", "holder": 0,
        "oscillator": {"wave": "sine", "period": 1, "center": 1e308, "amplitude": 1e308, "phase": 0}}]})", false));
    CHECK(registry.find("/level") != nullptr);
    Animation playing = *registry.find("/level");
    playing.state = timeline::State::Playing;
    CHECK(registry.set("/level", playing));
    for (int i = 0; i < 8; ++i) {
        registry.step(0.25, sink);
        CHECK(std::isfinite(show.level) && show.level >= 0 && show.level <= 10);
    }
}

void aFadeKeepsItsAnimationFromWriting()
{
    Show show;
    Registry registry;
    tree::PresetPlayback playback;
    TreeSink sink(show.tree, &playback);
    registry.set("/level", ramp());
    registry.step(0, sink);
    tree::Preset p;
    p.fade = 2;
    p.values["/level"] = "[8]";
    playback.start(show.tree, p);
    CHECK(playback.drives("/level"));
    const double before = show.level;
    registry.step(0.5, sink); // the animation waits
    CHECK(near(show.level, before));
    playback.advance(show.tree, 0.5);
    CHECK(show.level != before);
    playback.advance(show.tree, 5);
    CHECK(!playback.drives("/level") && near(show.level, 8));
    registry.step(0.25, sink); // the fade is over: the animation writes again
    CHECK(!near(show.level, 8));
}

// Told something before its first frame, an animation has still started: its "current value" is read, its first key fired
void toldSomethingBeforeItsFirstFrame()
{
    for (const auto action : {timeline::Action::Play, timeline::Action::Speed, timeline::Action::Pause}) {
        Show show;
        Registry registry;
        TreeSink sink(show.tree);
        Animation a = ramp();
        a.tracks[0].keys[0].isCurrentValue = true;
        show.level = 2;
        CHECK(registry.set("/level", a));
        registry.control("/level", action, 1, timeline::Loop::Loop, 0, sink);
        registry.step(action == timeline::Action::Pause ? 0 : 2, sink);
        CHECK(near(show.level, action == timeline::Action::Pause ? 2 : 3)); // from 2, half way to 4

        Animation events = ramp();
        events.tracks[0].mode = Mode::Events;
        events.tracks[0].keys = {key(0, 7)};
        CHECK(registry.set("/other", events));
        registry.control("/other", action, 1, timeline::Loop::Loop, 0, sink);
        CHECK(near(show.other, 7));
    }
}

// "The current value" of a colour and of a point, whether the tree has a node for each number or one for all
void compoundsStartFromTheirCurrentValue()
{
    tree::Tree tree;
    std::map<std::string, ValueList> values;
    const auto add = [&](const std::string &path, const std::string &type) {
        for (std::size_t i = 0; i < type.size(); ++i) values[path].emplace_back(0.1 * double(i + 1));
        auto &node = tree.add(path);
        node.type = type;
        node.access = 3;
        node.get = [&values, path] { return values.at(path); };
        node.set = [&values, path](const ValueList &v) {
            values.at(path) = v;
            return true;
        };
    };
    add("/tint", "fff");
    add("/place", "ff");
    for (const char *part : {"/wash/r", "/wash/g", "/wash/b", "/spot/x", "/spot/y"}) add(part, "f");

    TreeSink sink(tree);
    std::array<double, 3> rgb{};
    CHECK(sink.currentColor(0, "/tint", &rgb) && near(rgb[0], 0.1) && near(rgb[2], 0.3));
    CHECK(sink.currentColor(0, "/wash", &rgb) && near(rgb[2], 0.1));
    CHECK(!sink.currentColor(0, "/place", &rgb) && !sink.currentColor(0, "/nothing", &rgb));
    double y = 0;
    CHECK(sink.currentNumber(0, "/place/y", &y) && near(y, 0.2) && sink.currentNumber(0, "/spot/y", &y) && near(y, 0.1));
    CHECK(!sink.currentNumber(0, "/place/z", &y) && !sink.currentNumber(0, "/tint/x", &y));

    // Through an animation: nothing jumps as it starts
    Registry registry;
    Animation a = ramp();
    a.tracks[0].color = true;
    a.tracks[0].keys[0].isCurrentValue = true;
    CHECK(registry.set("/tint", a));
    registry.step(0, sink);
    CHECK(near(values["/tint"][1].number().value_or(0), 0.2));
}

void aPresetCarriesAnimations()
{
    Show show;
    Registry registry;
    TreeSink sink(show.tree);
    registry.set("/level", ramp());
    registry.step(0, sink);
    registry.step(2, sink); // it is at 2
    const tree::Preset captured = tree::capture(show.tree, {}, {}, &registry);
    CHECK(captured.animations.count("/level") == 1 && captured.animations.count("/other") == 0);
    // It reads back from text
    const tree::Preset again = tree::Preset::fromJson(captured.toJson());
    CHECK(again.animations.count("/level") == 1);

    // Another show, with no animation: a recall brings it, where it was
    Show other;
    Registry theirs;
    TreeSink theirSink(other.tree);
    const auto result = tree::recall(other.tree, again, &theirs);
    CHECK_EQ(result.animations, 1);
    CHECK(theirs.find("/level") != nullptr);
    theirs.step(0, theirSink);
    CHECK(near(other.level, 2)); // playing from where it was
    theirs.step(1, theirSink);
    CHECK(near(other.level, 3));

    // With a rewind, it starts again from its start
    tree::Preset rewound = again;
    rewound.rewind.insert("/level");
    CHECK(tree::Preset::fromJson(rewound.toJson()).rewind.count("/level") == 1);
    tree::recall(other.tree, rewound, &theirs);
    theirs.step(0, theirSink);
    CHECK(near(other.level, 0));

    // A preset that holds no animation but asks for the rewind restarts the one it finds
    theirs.step(2, theirSink);
    CHECK(near(other.level, 2));
    tree::Preset onlyRewind;
    onlyRewind.rewind.insert("/level");
    tree::recall(other.tree, onlyRewind, &theirs);
    theirs.step(0, theirSink);
    CHECK(near(other.level, 0));

    // Without a store, nothing of the animations is touched (and a preset still recalls its values)
    Show plain;
    const auto none = tree::recall(plain.tree, again);
    CHECK_EQ(none.animations, 0);

    // A locked parameter keeps its animation
    Show locked;
    Registry mine;
    locked.tree.setLocked("/level", true);
    const auto refused = tree::recall(locked.tree, again, &mine);
    CHECK(mine.find("/level") == nullptr && refused.locked >= 1);
}

void savedWithTheProject()
{
    Registry registry;
    registry.set("/level", ramp());
    registry.set("/other", ramp());
    const std::string text = registry.toJson();
    Registry back;
    CHECK(back.load(text));
    CHECK(back.addresses().size() == 2 && back.toJson() == text);
    CHECK(!back.load("{}") && back.addresses().size() == 2); // all or nothing
    CHECK(!back.load(R"({"animations":{"/a":{"id":1,"tracks":[]}}})"));
    CHECK(back.addresses().size() == 2);
}

} // namespace

int main()
{
    hugeNumbersStayInRange();
    anAnimationRemovedWhileItWrites();
    anAnimationRemovedWhileACommandWrites();
    whatIsAskedWhileItStepsWaits();
    aStepFromTheWriteDoesNotRecurse();
    writesIntoTheTree();
    aFadeKeepsItsAnimationFromWriting();
    toldSomethingBeforeItsFirstFrame();
    compoundsStartFromTheirCurrentValue();
    aPresetCarriesAnimations();
    savedWithTheProject();
    return pxs_test::finish("animation_registry");
}
