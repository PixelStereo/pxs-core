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

// A value written reaches the application, which may ask the runner to change from where it is called (remove an interaction, load a
// document, reset): it is refused, nothing is done, and it works once the step is over
class ChangingHost final : public FakeHost
{
public:
    Runner *runner = nullptr;
    std::vector<std::uint64_t> ids;
    int refused = 0, asked = 0;
    bool write(std::uint64_t holder, const std::string &path, const Value &value) override
    {
        const bool wrote = FakeHost::write(holder, path, value);
        if (runner) {
            for (const std::uint64_t id : ids) refused += !runner->removeInteraction(id);
            refused += !runner->load("{}") + !runner->reset() + !runner->setInteractions({}) + !runner->addInteraction(Interaction::made(Source::Internal));
            asked += int(ids.size()) + 4;
        }
        return wrote;
    }
};

void theRunnerIsNotChangedWhileItSteps()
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
    runner.step(dt);
    CHECK(host.asked > 0 && host.refused == host.asked);
    CHECK_EQ(runner.interactions().size(), std::size_t(3));
    host.runner = nullptr; // the step is over: the same calls work
    for (const std::uint64_t id : host.ids) CHECK(runner.removeInteraction(id));
    CHECK(runner.interactions().empty());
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

} // namespace

int main()
{
    theRunnerIsNotChangedWhileItSteps();
    sharedThenTarget();
    fanOut();
    pickUpAndJump();
    triggerEdges();
    togglePerPress();
    action();
    queueAndLearning();
    document();
    return pxs_test::finish("interaction_runner");
}
