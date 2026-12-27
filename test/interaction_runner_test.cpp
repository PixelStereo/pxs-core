// The interactions run, against a host of their own: what an application gives (its values, their declarations) and what it is written
#include <pxs/core/interaction/runner.h>

#include "check.h"

#include <cmath>
#include <map>
#include <string>
#include <utility>

using namespace pxs::core;
using namespace pxs::core::interaction;

namespace {

struct Slot {
    Info info;
    double number = 0;
    int writes = 0, fires = 0;
};

class FakeHost : public Host
{
public:
    std::map<std::pair<std::uint64_t, std::string>, Slot> slots;
    std::vector<std::pair<std::uint64_t, bool>> answers;
    int calls = 0; // every call the runner made to it

    Slot &add(std::uint64_t holder, const std::string &path, Info::Type type = Info::Type::Float, double min = 0, double max = 1)
    {
        Slot &s = slots[{holder, path}];
        s.info.type = type;
        s.info.min = min;
        s.info.max = max;
        s.info.step = 0.001;
        if (type == Info::Type::Choice) s.info.choices = {"a", "b", "c"};
        return s;
    }
    Slot &at(std::uint64_t holder, const std::string &path) { return slots.at({holder, path}); }

    bool info(std::uint64_t holder, const std::string &path, Info *out) const override
    {
        ++const_cast<FakeHost *>(this)->calls;
        const auto s = slots.find({holder, path});
        if (s == slots.end()) return false;
        *out = s->second.info;
        return true;
    }
    bool read(std::uint64_t holder, const std::string &path, double *value) const override
    {
        ++const_cast<FakeHost *>(this)->calls;
        const auto s = slots.find({holder, path});
        if (s == slots.end()) return false;
        *value = s->second.number;
        return true;
    }
    bool write(std::uint64_t holder, const std::string &path, const Value &value) override
    {
        ++calls;
        const auto s = slots.find({holder, path});
        if (s == slots.end()) return false;
        if (value.isNil()) {
            ++s->second.fires;
            return true;
        }
        if (s->second.info.type == Info::Type::Choice) {
            const auto &choices = s->second.info.choices;
            const auto k = std::find(choices.begin(), choices.end(), value.text());
            s->second.number = double(k - choices.begin());
        } else {
            s->second.number = value.number().value_or(0);
        }
        ++s->second.writes;
        return true;
    }
    void fired(std::uint64_t interaction, bool met) override { answers.emplace_back(interaction, met); }
};

Event key(const std::string &name, double value)
{
    Event e;
    e.source = Source::Keyboard;
    e.address = name;
    e.value = value;
    return e;
}

Stage times(double a)
{
    Stage s = Stage::made(filter::Kind::Math);
    s.op = filter::MathOp::Multiply;
    s.a = a;
    return s;
}

bool near(double a, double b) { return std::abs(a - b) < 1e-9; }

constexpr double dt = 1.0 / 60;
// A timeline's track, as OSCQlock publishes it: its value at its own address, the source of what it drives
const std::string track = "timelines/main/tracks/dimmer/output";

void sharedThenTarget()
{
    FakeHost host;
    host.add(0, track).number = 0.25;
    host.add(7, "level", Info::Type::Float, 0, 10);
    Runner runner(host);
    Interaction it = Interaction::made(Source::Internal);
    it.sourcePath = track;
    it.sharedFilters = {times(2)};
    it.filters = {times(10)};
    it.holder = 7;
    it.path = "level";
    const std::uint64_t id = runner.addInteraction(it);
    runner.step(dt);
    CHECK(near(host.at(7, "level").number, 5)); // through the shared, then its own filters
    CHECK(runner.sharedOutput(id) && near(*runner.sharedOutput(id), 0.5));
    const int writes = host.at(7, "level").writes;
    runner.step(dt);
    CHECK_EQ(host.at(7, "level").writes, writes); // an unchanged source writes nothing
    host.at(0, track).number = 0.3;
    runner.step(dt);
    CHECK(near(host.at(7, "level").number, 6));
    CHECK_EQ(runner.interactions().front().name, std::string("Interaction 1"));
}

// A value written reaches the application, which may ask the runner to change from where it is called: the step walks the list it began
// with, the calls answer at once, and what they asked is made, in order, when the step is over
class ChangingHost final : public FakeHost
{
public:
    Runner *runner = nullptr;
    std::vector<std::uint64_t> ids;
    std::uint64_t added = 0;
    std::size_t listDuring = 0;
    bool unknown = true, brokenLoad = true, brokenGraph = true;
    bool write(std::uint64_t holder, const std::string &path, const Value &value) override
    {
        const bool wrote = FakeHost::write(holder, path, value);
        if (runner && !added) {
            listDuring = runner->interactions().size();
            Interaction x = Interaction::made(Source::Internal);
            x.sourcePath = track;
            x.holder = 1;
            x.path = "level";
            x.filters = {times(2)};
            added = runner->addInteraction(x);
            runner->removeInteraction(ids[0]);
            Interaction off = runner->interactions()[1];
            off.enabled = false;
            runner->setInteraction(off);
            runner->setInteraction(x); // the one that waits to join: it is known
            unknown = runner->setInteraction(Interaction()) || runner->removeInteraction(9999);
            std::string why;
            brokenLoad = runner->load("{", &why) || why.empty();
            Graph cycle;
            cycle.nodes.resize(1);
            cycle.nodes[0].id = 1;
            cycle.edges.push_back({1, 1});
            brokenGraph = runner->setGraph(cycle, &why);
        }
        return wrote;
    }
};

void theRunnerChangesWhenTheStepIsOver()
{
    ChangingHost host;
    host.add(0, track).number = 0.25;
    for (std::uint64_t holder = 1; holder <= 3; ++holder) host.add(holder, "level", Info::Type::Float, 0, 10);
    Runner runner(host);
    host.runner = &runner;
    for (std::uint64_t holder = 1; holder <= 3; ++holder) {
        Interaction it = Interaction::made(Source::Internal);
        it.sourcePath = track;
        it.holder = holder;
        it.path = "level";
        host.ids.push_back(runner.addInteraction(it));
    }
    runner.step(dt);
    CHECK_EQ(host.listDuring, std::size_t(3)); // the list does not change under the step…
    for (std::uint64_t holder = 1; holder <= 3; ++holder) CHECK_EQ(host.at(holder, "level").writes, 1); // …which walked all of it
    CHECK(host.added != 0);
    CHECK(!host.unknown && !host.brokenLoad && !host.brokenGraph); // what is unknown or invalid is answered at once
    const auto &list = runner.interactions(); // and made now, in the order it was asked
    CHECK_EQ(list.size(), std::size_t(3));
    CHECK(!runner.removeInteraction(host.ids[0]));
    CHECK(list[0].id == host.ids[1] && !list[0].enabled);
    CHECK(list[1].id == host.ids[2] && list[2].id == host.added);
    runner.step(dt);
    CHECK_EQ(host.at(2, "level").writes, 1); // the one switched off writes no more
    CHECK(near(host.at(1, "level").number, 0.5) && host.at(1, "level").writes == 2); // the one added does
    CHECK(runner.graph().nodes.empty());
}

void fanOut()
{
    FakeHost host;
    host.add(0, track).number = 0.25;
    host.add(1, "a", Info::Type::Float, 0, 10);
    host.add(2, "b", Info::Type::Float, 0, 10);
    Runner runner(host);
    Interaction it = Interaction::made(Source::Internal);
    it.sourcePath = track;
    it.sharedFilters = {times(2)}; // no target of its own
    const std::uint64_t id = runner.addInteraction(it);
    using Kind = Graph::Kind;
    Graph graph;
    Graph::Node source{10, Kind::Source, {}};
    source.mapping = id;
    source.settings.source = Source::Internal;
    source.settings.sourcePath = "shared";
    Interaction toA;
    toA.holder = 1;
    toA.path = "a";
    Interaction toB;
    toB.holder = 2;
    toB.path = "b";
    toB.filters = {times(3)};
    graph.nodes = {source, {11, Kind::Destination, toA}, {12, Kind::Destination, toB}};
    CHECK(graph.connect(10, 11) && graph.connect(10, 12));
    std::string error;
    CHECK(runner.setGraph(graph, &error));
    runner.step(dt);
    CHECK(near(host.at(1, "a").number, 0.5));
    CHECK(near(host.at(2, "b").number, 1.5)); // the shared result, then its own filter
    host.at(0, track).number = 0.5;
    runner.step(dt);
    CHECK(near(host.at(1, "a").number, 1) && near(host.at(2, "b").number, 3));
}

void pickUpAndJump()
{
    FakeHost host;
    host.add(0, "fader").number = 0.2;
    host.add(1, "x").number = 0.8;
    host.add(1, "y").number = 0.8;
    Runner runner(host);
    Interaction pick = Interaction::made(Source::Internal);
    pick.sourcePath = "fader";
    pick.takeover = Takeover::PickUp;
    pick.holder = 1;
    pick.path = "x";
    Interaction jump = pick;
    jump.takeover = Takeover::Jump;
    jump.path = "y";
    runner.addInteraction(pick);
    runner.addInteraction(jump);
    runner.step(dt);
    CHECK(near(host.at(1, "x").number, 0.8)); // held while far from the target
    CHECK(near(host.at(1, "y").number, 0.2)); // set at once
    host.at(0, "fader").number = 0.9;          // crosses the target's 0.8
    runner.step(dt);
    CHECK(near(host.at(1, "x").number, 0.9));
}

void triggerEdges()
{
    FakeHost host;
    host.add(0, "go", Info::Type::Trigger);
    Runner runner(host);
    Interaction it = Interaction::made(Source::Keyboard);
    it.key = "Space";
    it.path = "go";
    runner.addInteraction(it);
    for (double v : {1.0, 0.0, 1.0, 0.0}) runner.feed(key("Space", v));
    runner.step(dt);
    CHECK_EQ(host.at(0, "go").fires, 2); // two presses in a frame: two fires
}

void togglePerPress()
{
    FakeHost host;
    host.add(0, "on", Info::Type::Bool);
    Runner runner(host);
    Interaction it = Interaction::made(Source::Keyboard);
    it.key = "T";
    it.path = "on";
    it.filters = {Stage::made(filter::Kind::Toggle)};
    runner.addInteraction(it);
    runner.feed(key("T", 1));
    runner.feed(key("T", 0));
    runner.step(dt);
    CHECK(near(host.at(0, "on").number, 1));
    for (double v : {1.0, 0.0, 1.0, 0.0}) runner.feed(key("T", v));
    runner.step(dt);
    CHECK(near(host.at(0, "on").number, 1)); // off then on again
    runner.feed(key("T", 1));
    runner.step(dt);
    CHECK(near(host.at(0, "on").number, 0));
}

void action()
{
    FakeHost host;
    host.add(0, "fader").number = 0.2;
    host.add(3, "mode", Info::Type::Choice);
    Runner runner(host);
    Interaction it = Interaction::made(Source::Internal);
    it.sourcePath = "fader";
    it.mode = Mode::Action;
    it.conditions = {Condition{ConditionOp::GreaterOrEqual, 0.5, 1}};
    Consequence toC;
    toC.holder = 3;
    toC.path = "mode";
    toC.value = 2;
    Consequence toA = toC;
    toA.value = 0;
    it.onTrue = {toC};
    it.onFalse = {toA};
    const std::uint64_t id = runner.addInteraction(it);
    runner.step(dt);
    CHECK(host.at(3, "mode").writes == 0 && host.answers.empty()); // a first answer false: nothing
    host.at(0, "fader").number = 0.8;
    runner.step(dt);
    CHECK(near(host.at(3, "mode").number, 2) && host.answers.size() == 1 && host.answers.back() == std::make_pair(id, true));
    host.at(0, "fader").number = 0.9;
    runner.step(dt);
    CHECK_EQ(host.answers.size(), std::size_t(1)); // still true: nothing again
    host.at(0, "fader").number = 0.1;
    runner.step(dt);
    CHECK(near(host.at(3, "mode").number, 0) && host.answers.back() == std::make_pair(id, false));
}

// A point: X and Y, each from its own source, are written together, in raw XY units, or not at all
void point()
{
    FakeHost host;
    host.add(0, "fx").number = 0.25;
    host.add(0, "fy").number = 0.5;
    Info x = host.add(2, "pos/x", Info::Type::Float, 0, 100).info;
    x.pointComponent = 0;
    host.at(2, "pos/x").info = x;
    Info y = host.add(2, "pos/y", Info::Type::Float, 0, 100).info;
    y.pointComponent = 1;
    host.at(2, "pos/y").info = y;
    Runner runner(host);
    Interaction it = Interaction::made(Source::Internal);
    it.sourcePath = "fx";
    it.holder = 2;
    it.path = "pos";
    it.filters = {times(100)};
    Interaction yin = Interaction::made(Source::Internal);
    yin.sourcePath = "fy";
    yin.filters = {times(100)};
    it.xyInputs = {yin};
    runner.addInteraction(it);
    runner.step(dt);
    CHECK(near(host.at(2, "pos/x").number, 25) && near(host.at(2, "pos/y").number, 50));
    const int writes = host.at(2, "pos/x").writes;
    runner.step(dt);
    CHECK_EQ(host.at(2, "pos/x").writes, writes); // nothing changed: nothing written
    host.at(0, "fy").number = 0.75;
    runner.step(dt);
    CHECK(near(host.at(2, "pos/x").number, 25) && near(host.at(2, "pos/y").number, 75));
    host.slots.erase({2, "pos/y"}); // a Y that is gone: no half of a point
    host.at(0, "fx").number = 0.5;
    runner.step(dt);
    CHECK(near(host.at(2, "pos/x").number, 25));
}

// A whole colour followed: each channel through the chain, written to the target's three channels
void colour()
{
    FakeHost host;
    for (const char *c : {"r", "g", "b"}) {
        host.add(0, std::string("src/") + c);
        host.add(4, std::string("lamp/") + c);
    }
    host.at(0, "src/r").number = 0.2;
    host.at(0, "src/g").number = 0.4;
    host.at(0, "src/b").number = 0.6;
    Runner runner(host);
    Interaction it = Interaction::made(Source::Internal);
    it.sourcePath = "src";
    it.holder = 4;
    it.path = "lamp";
    it.filters = {times(0.5)};
    runner.addInteraction(it);
    runner.step(dt);
    CHECK(near(host.at(4, "lamp/r").number, 0.1) && near(host.at(4, "lamp/g").number, 0.2) && near(host.at(4, "lamp/b").number, 0.3));
    host.at(0, "src/g").number = 1;
    runner.step(dt);
    CHECK(near(host.at(4, "lamp/g").number, 0.5) && near(host.at(4, "lamp/r").number, 0.1));
}

// What the target is decides how the number is written: a switch above a half, a choice by its index, a trigger on each rise
void targets()
{
    FakeHost host;
    host.add(0, "knob").number = 0;
    host.add(5, "on", Info::Type::Bool);
    host.add(5, "mode", Info::Type::Choice);
    host.add(5, "go", Info::Type::Trigger);
    host.add(5, "steps", Info::Type::Int, 0, 10);
    Runner runner(host);
    for (const char *path : {"on", "mode", "go", "steps"}) {
        Interaction it = Interaction::made(Source::Internal);
        it.sourcePath = "knob";
        it.holder = 5;
        it.path = path;
        runner.addInteraction(it);
    }
    runner.step(dt);
    host.at(0, "knob").number = 1;
    runner.step(dt);
    CHECK(near(host.at(5, "on").number, 1));
    CHECK(near(host.at(5, "mode").number, 1)); // the choice of that index
    CHECK_EQ(host.at(5, "go").fires, 1);
    CHECK(near(host.at(5, "steps").number, 1)); // a number is written as the chain gives it, held in the range
    host.at(0, "knob").number = 0.4;
    runner.step(dt);
    CHECK(near(host.at(5, "on").number, 0));
    CHECK_EQ(host.at(5, "go").fires, 1); // a fall fires nothing
    host.at(0, "knob").number = 1;
    runner.step(dt);
    CHECK_EQ(host.at(5, "go").fires, 2);
}

// An action with no condition does its "if true" each value; with several, all of them or any one
void actionConditions()
{
    FakeHost host;
    host.add(0, "a").number = 0;
    host.add(3, "out").number = 0;
    Runner runner(host);
    Consequence set;
    set.holder = 3;
    set.path = "out";
    set.value = 1;
    Interaction every = Interaction::made(Source::Internal);
    every.sourcePath = "a";
    every.mode = Mode::Action;
    every.onTrue = {set};
    runner.addInteraction(every);
    host.at(0, "a").number = 0.3;
    runner.step(dt);
    CHECK_EQ(host.at(3, "out").writes, 1);
    host.at(0, "a").number = 0.4;
    runner.step(dt);
    CHECK_EQ(host.at(3, "out").writes, 2); // each value, not only a change of the answer
    runner.setInteractions({});
    host.answers.clear();
    for (const bool all : {true, false}) {
        Interaction it = Interaction::made(Source::Internal);
        it.sourcePath = "a";
        it.mode = Mode::Action;
        it.conditionsAll = all;
        it.conditions = {Condition{ConditionOp::Greater, 0.5, 1}, Condition{ConditionOp::Less, 0.2, 1}};
        it.onTrue = {set};
        runner.addInteraction(it);
    }
    host.at(0, "a").number = 0.9; // above 0.5, not below 0.2: any, not all
    runner.step(dt);
    CHECK_EQ(host.answers.size(), std::size_t(1));
    CHECK(host.answers.front().second);
}

void queueAndLearning()
{
    FakeHost host;
    Runner runner(host);
    Interaction osc = Interaction::made(Source::Osc);
    osc.oscAddress = "/fader/1";
    runner.addInteraction(osc);
    CHECK(runner.oscAddressClaimed("/fader/1") && !runner.oscAddressClaimed("/fader/2"));
    CHECK(!runner.wantsMidi());
    runner.setLearning(true);
    CHECK(runner.wantsMidi());
    const int calls = host.calls;
    runner.feed(key("A", 1));
    runner.feed(key("A", 1));
    runner.feed(key("B", 0)); // released: not learned
    CHECK_EQ(host.calls, calls); // feed never calls the host
    CHECK(runner.takeLearned(0.3).empty()); // settles on the steps' time, not on a clock
    runner.step(0.2);
    CHECK(runner.takeLearned(0.3).empty());
    runner.step(0.2);
    const auto learned = runner.takeLearned(0.3);
    CHECK(learned.size() == 1 && learned.front().address == "A");
    for (int i = 0; i < 9000; ++i) runner.feed(key("A", 1));
    CHECK(runner.droppedEvents() > 0); // a flood is cut
    runner.step(dt);
}

void document()
{
    FakeHost host;
    host.add(0, track).number = 0.25;
    host.add(1, "a", Info::Type::Float, 0, 10);
    Runner runner(host);
    Interaction it = Interaction::made(Source::Internal);
    it.sourcePath = track;
    it.sharedFilters = {times(2)};
    it.name = "Dimmer";
    const std::uint64_t id = runner.addInteraction(it);
    Graph graph;
    Graph::Node source{10, Graph::Kind::Source, {}};
    source.mapping = id;
    source.settings.sourcePath = "shared";
    Interaction toA;
    toA.holder = 1;
    toA.path = "a";
    graph.nodes = {source, {11, Graph::Kind::Destination, toA}};
    CHECK(graph.connect(10, 11) && runner.setGraph(graph));
    runner.setInteractions(runner.interactions(), {Group{4, "Stage", 0}});
    const std::string saved = runner.toJson();

    FakeHost other;
    other.add(0, track).number = 0.25;
    other.add(1, "a", Info::Type::Float, 0, 10);
    Runner reopened(other);
    std::string error;
    CHECK(reopened.load(saved, &error));
    CHECK(reopened.interactions().size() == 1 && reopened.interactions()[0].name == "Dimmer" && reopened.groups().size() == 1);
    CHECK_EQ(reopened.toJson(), saved);
    reopened.step(dt);
    CHECK(near(other.at(1, "a").number, 0.5)); // the same document drives the same way

    // All or nothing: a document whose graph does not compile changes nothing
    const std::string bad = R"({"interactions": [{"id": "1", "name": "Other"}],
        "interaction_graph": {"version": 1, "nodes": [{"id": "1", "kind": 2}, {"id": "2", "kind": 2}], "edges": [{"from": "1", "to": "2"}]}})";
    CHECK(!reopened.load(bad, &error) && !error.empty());
    CHECK(reopened.interactions().size() == 1 && reopened.interactions()[0].name == "Dimmer" && reopened.graph().nodes.size() == 2);
    CHECK(!reopened.load("{", &error));
    CHECK(!reopened.load(R"({"interactions": [{"if_true": [{"osc_destination": "h:1", "osc_arguments": )" + std::string(100000, '[') +
                         std::string(100000, ']') + "}]}]}", &error));
    CHECK(reopened.interactions().size() == 1 && reopened.interactions()[0].name == "Dimmer");
    // Two interactions with one id: the second is given another
    CHECK(reopened.load(R"({"interactions": [{"id": "3"}, {"id": "3"}]})"));
    CHECK(reopened.interactions().size() == 2 && reopened.interactions()[0].id != reopened.interactions()[1].id);
}

// A host may sleep between two values: it is told when to wake, and asks after a step whether to go on
void needsFramesOnlyWhileItMoves()
{
    FakeHost host;
    host.add(0, "level");
    Runner runner(host);
    int woken = 0;
    runner.onActivity([&] { ++woken; });
    CHECK(!runner.needsFrames());
    Interaction it = Interaction::made(Source::Osc);
    it.oscAddress = "/a";
    it.path = "level";
    it.filters = {Stage::remap(0, 1, 0, 1), Stage::made(filter::Kind::Toggle)}; // each value at once: no frame between two
    it.id = runner.addInteraction(it);
    CHECK(woken == 1 && !runner.needsFrames());
    Event e;
    e.source = Source::Osc;
    e.address = "/a";
    e.value = 1;
    runner.feed(e);
    CHECK(woken == 2 && runner.needsFrames());
    runner.step(0.01);
    CHECK(!runner.needsFrames());
    for (const bool shared : {true, false}) { // a filter that takes time, wherever it is
        Interaction slow = it;
        (shared ? slow.sharedFilters : slow.filters) = std::vector<Stage>{Stage::made(filter::Kind::Average)};
        CHECK(runner.setInteraction(slow) && runner.needsFrames());
        slow.enabled = false;
        CHECK(runner.setInteraction(slow) && !runner.needsFrames());
    }

    // What a document cannot hold is not added
    runner.setInteractions(std::vector<Interaction>(kMaxInteractions));
    CHECK(runner.addInteraction(it) == 0 && runner.interactions().size() == kMaxInteractions);
}

// A node moved on the graph's page is no news for the targets
void aGraphEditedElsewhere()
{
    FakeHost host;
    host.add(0, track).number = 0.25;
    host.add(1, "a");
    host.add(1, "b");
    Runner runner(host);
    Graph graph;
    Graph::Node source{10, Graph::Kind::Source, Interaction::made(Source::Internal)};
    source.settings.sourcePath = track;
    Interaction toA = Interaction::made(Source::Internal);
    toA.holder = 1;
    toA.path = "a";
    graph.nodes = {source, {11, Graph::Kind::Destination, toA}};
    CHECK(graph.connect(10, 11) && runner.setGraph(graph));
    runner.step(dt);
    CHECK(near(host.at(1, "a").number, 0.25));
    host.at(1, "a").number = 0.8; // by hand
    graph.nodes[1].x = 120;
    CHECK(runner.setGraph(graph));
    runner.step(dt);
    CHECK(near(host.at(1, "a").number, 0.8));
    graph.nodes[1].settings.path = "b"; // another target: written at once
    CHECK(runner.setGraph(graph));
    runner.step(dt);
    CHECK(near(host.at(1, "b").number, 0.25) && near(host.at(1, "a").number, 0.8));
    CHECK(runner.load(runner.toJson())); // another document
    host.at(1, "b").number = 0.8;
    runner.step(dt);
    CHECK(near(host.at(1, "b").number, 0.25));
}

void groupsInALoop()
{
    FakeHost host;
    Runner runner(host);
    runner.setInteractions({}, {Group{1, "A", 2}, Group{2, "B", 3}, Group{3, "C", 1}, Group{4, "Under", 1}, Group{5, "Itself", 5}});
    for (const Group &g : runner.groups()) { // each one is under the top level
        std::uint64_t up = g.parent;
        for (int k = 0; up && k < 10; ++k)
            for (const Group &x : runner.groups())
                if (x.id == up) {
                    up = x.parent;
                    break;
                }
        CHECK_EQ(up, std::uint64_t(0));
    }
    CHECK_EQ(runner.groups()[3].parent, std::uint64_t(1));
}

// The same scene asked for again, after another was chosen by hand: it comes back. And what is chosen by hand stays while nothing new comes
void aChoiceMovedByHand()
{
    FakeHost host;
    Slot &mode = host.add(5, "mode", Info::Type::Choice);
    Runner runner(host);
    Interaction it = Interaction::made(Source::Keyboard);
    it.key = "s";
    it.holder = 5;
    it.path = "mode";
    runner.addInteraction(it);
    const auto press = [&runner] {
        runner.feed(key("s", 1));
        runner.step(dt);
    };
    press();
    CHECK(near(mode.number, 1) && mode.writes == 1);
    press();
    CHECK_EQ(mode.writes, 1); // it is there already
    mode.number = 2;
    for (int i = 0; i < 10; ++i) runner.step(dt);
    CHECK(near(mode.number, 2));
    press();
    CHECK(near(mode.number, 1) && mode.writes == 2);
}

void aChoiceByNumber()
{
    Info info;
    info.choices = {"a", "b", "c"};
    CHECK_EQ(info.choiceAt(-4), std::size_t(0));
    CHECK_EQ(info.choiceAt(0.6), std::size_t(1));
    CHECK_EQ(info.choiceAt(3e9), std::size_t(2)); // more than an int holds
    CHECK_EQ(info.choiceAt(std::nan("")), std::size_t(0));
}

} // namespace

int main()
{
    theRunnerChangesWhenTheStepIsOver();
    sharedThenTarget();
    fanOut();
    pickUpAndJump();
    triggerEdges();
    togglePerPress();
    action();
    actionConditions();
    point();
    colour();
    targets();
    queueAndLearning();
    document();
    needsFramesOnlyWhileItMoves();
    aGraphEditedElsewhere();
    groupsInALoop();
    aChoiceMovedByHand();
    aChoiceByNumber();
    return pxs_test::finish("interaction_runner");
}
