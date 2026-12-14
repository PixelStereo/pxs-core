// Interactions: the model, its JSON, the chain of one interaction, the graph
#include <pxs/core/interaction/graph.h>
#include <pxs/core/interaction/interaction.h>

#include "check.h"

#include <cmath>
#include <string>

using namespace pxs::core;
using namespace pxs::core::interaction;
using Kind = Graph::Kind;

namespace {

Stage times(double a)
{
    Stage s = Stage::made(filter::Kind::Math);
    s.op = filter::MathOp::Multiply;
    s.a = a;
    return s;
}

void holders()
{
    Interaction a = Interaction::made(Source::Keyboard);
    a.holder = 7; // its target
    Interaction b = Interaction::made(Source::Internal);
    b.sourceHolder = 8;
    Interaction c = Interaction::made(Source::Osc); // holder 0: the application's own
    Consequence act;
    act.holder = 9;
    c.onTrue.push_back(act);
    Consequence off;
    off.holder = 11;
    c.onFalse.push_back(off);
    Interaction xy = Interaction::made(Source::Midi);
    Interaction y = Interaction::made(Source::Midi);
    y.sourceHolder = 10;
    xy.xyInputs.push_back(y);
    CHECK((referencedHolders(std::vector<Interaction>{a, b, c, xy}) == std::set<std::uint64_t>{7, 8, 9, 10, 11}));
    CHECK(referencedHolders(std::vector<Interaction>{}).empty());
    CHECK(referencedHolders(std::vector<Interaction>{Interaction::made(Source::Osc)}).empty());
    Graph graph;
    Graph::Node node;
    node.id = 1;
    node.settings = a;
    graph.nodes.push_back(node);
    CHECK((referencedHolders(graph) == std::set<std::uint64_t>{7}));
}

void conditions()
{
    CHECK((Condition{ConditionOp::Equal, 0.5, 1}.test(0.5000001)));
    CHECK((!Condition{ConditionOp::Greater, 0.5, 1}.test(0.5)));
    CHECK((Condition{ConditionOp::GreaterOrEqual, 0.5, 1}.test(0.5)));
    CHECK((Condition{ConditionOp::InRange, 1, 0}.test(0.5))); // a range either way round
    CHECK((Condition{ConditionOp::OutOfRange, 0, 1}.test(1.5)));
    Interaction it;
    CHECK(it.conditionsMet(0)); // none: true
    it.conditions = {{ConditionOp::Greater, 0.2, 1}, {ConditionOp::Less, 0.8, 1}};
    CHECK(it.conditionsMet(0.5) && !it.conditionsMet(0.9));
    it.conditionsAll = false;
    CHECK(it.conditionsMet(0.9));
}

void matching()
{
    Interaction key = Interaction::made(Source::Keyboard);
    key.key = "Space";
    Event e;
    e.source = Source::Keyboard;
    e.address = "space";
    CHECK(key.matches(e)); // a key's name, whatever its case
    e.address = "Spac";
    CHECK(!key.matches(e));
    Interaction midi = Interaction::made(Source::Midi);
    CHECK(midi.takeover == Takeover::PickUp);
    midi.midiChannel = 2;
    midi.midiNumber = 7;
    Event m;
    m.source = Source::Midi;
    m.channel = 2;
    m.number = 7;
    CHECK(midi.matches(m));
    m.channel = 3;
    CHECK(!midi.matches(m));
    Interaction internal = Interaction::made(Source::Internal);
    Event i;
    i.source = Source::Internal;
    CHECK(!internal.matches(i)); // read each frame, never sent
    Interaction xy;
    xy.path = "pos";
    xy.xyInputs.push_back(Interaction{});
    CHECK(xy.drives("pos/x") && xy.drives("pos/y") && !xy.drives("pos/r"));
    Interaction colour;
    colour.path = "tint";
    CHECK(colour.drives("tint/g") && !colour.drives("tint/a"));
}

void chain()
{
    Interaction it;
    it.filters = {times(2)};
    it.master = 0.5;
    Processor p;
    CHECK(!p.step(it, 0.01)); // nothing came in yet
    p.input(it, 0.4);
    const auto out = p.step(it, 0.01);
    CHECK(out && std::abs(*out - 0.4) < 1e-12); // 0.4 × 2 × 0.5
    CHECK(p.level() && *p.level() == 0.4);

    Interaction shared;
    SharedChain sc;
    CHECK(sc.input(shared, 0.3) == 0.3); // no shared filter: the value as it comes
    shared.filters = {times(3)};
    CHECK(sc.input(shared, 0.1) && std::abs(*sc.input(shared, 0.1) - 0.3) < 1e-12);

    // Pick-up waits to meet the target, then follows; Jump sets it at once
    Interaction pick;
    pick.takeover = Takeover::PickUp;
    TargetState held;
    CHECK(!held.numberToWrite(pick, 0.2, 0.8, 0.01));
    CHECK(held.numberToWrite(pick, 0.9, 0.8, 0.01) == 0.9); // crossed the target
    TargetState jump;
    CHECK(jump.numberToWrite(Interaction{}, 0.2, 0.8, 0.01) == 0.2);

    ColorTargetState colour;
    const std::array<double, 4> want{{0.1, 0.2, 0.3, 1}}, now{{0.5, 0.5, 0.5, 1}};
    CHECK(!colour.toWrite(pick, want, now, 3, 0.004));
    CHECK((ColorTargetState{}.toWrite(Interaction{}, want, now, 3, 0.004) == want));
}

void json()
{
    Interaction it = Interaction::made(Source::Midi);
    it.id = 12;
    it.name = "Fader";
    it.group = 3;
    it.midiPort = "nanoKONTROL";
    it.midiChannel = 2;
    it.midiMessage = MidiKind::Note;
    it.midiNumber = 64;
    it.holder = 7;
    it.path = "opacity";
    it.master = 0.75;
    it.sharedFilters = {times(2)};
    Stage curve = Stage::made(filter::Kind::Curve);
    curve.curve[0].outDt = 0.2;
    curve.curve[0].outDv = 0.1;
    curve.curve[0].curve = timeline::kBezier;
    Stage envelope = Stage::made(filter::Kind::Envelope);
    envelope.adsrControl = "adsr1";
    envelope.name = "Flash";
    envelope.enabled = false;
    it.filters = {curve, envelope};
    const auto back = interactionFromJson(toJson(it));
    CHECK(back.has_value());
    if (back) {
        CHECK_EQ(back->id, std::uint64_t(12));
        CHECK_EQ(back->group, std::uint64_t(3));
        CHECK_EQ(back->midiPort, std::string("nanoKONTROL"));
        CHECK(back->midiMessage == MidiKind::Note && back->midiNumber == 64 && back->midiChannel == 2);
        CHECK(back->holder == 7 && back->path == "opacity" && back->master == 0.75);
        CHECK(back->takeover == Takeover::PickUp);
        CHECK(back->sharedFilters.size() == 1 && back->sharedFilters[0] == it.sharedFilters[0]);
        CHECK(back->filters.size() == 2 && back->filters[0] == curve && back->filters[1] == envelope);
        CHECK_EQ(toJson(*back), toJson(it));
    }

    // An Action, with a value set and an OSC message
    Interaction action = Interaction::made(Source::Internal);
    action.sourceHolder = 4;
    action.sourcePath = "timelines/main/tracks/dimmer/output";
    action.mode = Mode::Action;
    action.conditions = {{ConditionOp::InRange, 0.2, 0.8}};
    action.conditionsAll = false;
    Consequence set;
    set.holder = 9;
    set.path = "go";
    set.value = 2;
    set.time = 1.5;
    set.curve = 1;
    Consequence osc;
    osc.oscDestination = "10.0.0.2:9000";
    osc.oscAddress = "/cue";
    osc.oscArguments = R"(["$value",3,"go",true,null])";
    action.onTrue = {set, osc};
    action.onFalse = {set};
    const auto a = interactionFromJson(toJson(action));
    CHECK(a && a->isAction() && a->conditions == action.conditions && !a->conditionsAll);
    CHECK(a && a->onTrue.size() == 2 && a->onTrue[0] == set && a->onTrue[1].oscAddress == "/cue");
    CHECK(a && a->onTrue[1].oscArguments == R"(["$value",3,"go",true,null])");
    CHECK(a && a->sourceHolder == 4 && a->sourcePath == action.sourcePath);

    // An XY mapping: its Y input, never nested further, never an Action
    Interaction xy = Interaction::made(Source::Osc);
    xy.oscAddress = "/pad";
    xy.mode = Mode::Action;
    Interaction y = xy;
    y.oscArgument = 1;
    xy.xyInputs.push_back(y);
    const auto b = interactionFromJson(toJson(xy));
    CHECK(b && b->xyInputs.size() == 1 && b->xyInputs[0].oscArgument == 1 && !b->isAction());

    // Read leniently: ids are strings, a wrong type gives the default, every clamp
    const auto lenient = interactionFromJson(R"({"id": 5, "layer": "x12", "source": "midi", "channel": 40, "number": -3,
        "argument": -1, "audio_low": 30000, "audio_high": 10, "audio_feature": 9, "audio_gap": 9, "master": 3,
        "takeover": 1, "enabled": "no", "filters": [3, {"type": "nope"}], "if_true": [{"param": "", "time": 1000}]})");
    CHECK(lenient.has_value());
    if (lenient) {
        CHECK_EQ(lenient->id, std::uint64_t(0));
        CHECK_EQ(lenient->holder, std::uint64_t(0));
        CHECK(lenient->source == Source::Midi && lenient->midiChannel == 16 && lenient->midiNumber == 0 && lenient->oscArgument == 0);
        CHECK(lenient->audioLow == 20 && lenient->audioHigh == 20000); // clamped to 20000 and 20, then swapped
        CHECK(lenient->audioFeature == AudioFeature::Hit && lenient->audioGap == 2 && lenient->master == 1);
        CHECK(lenient->takeover == Takeover::Jump && lenient->enabled);
        CHECK(lenient->filters.size() == 1 && lenient->filters[0].kind == filter::Kind::Average); // an unknown type: Average
    }
    CHECK(!interactionFromJson("[1, 2]"));
    CHECK(!interactionFromJson("not json"));
    // Past a limit: refused
    std::string many = R"({"filters": [)";
    for (std::size_t i = 0; i <= kMaxStages; ++i) many += std::string(i ? "," : "") + R"({"type": "math"})";
    CHECK(!interactionFromJson(many + "]}"));
    CHECK(!interactionFromJson(R"({"name": ")" + std::string(kMaxText + 1, 'x') + R"("})"));
    // Nested past kMaxDepth (an OSC message's arguments, a key nothing reads): refused, never copied nor written (they recurse)
    const std::string deep = std::string(200000, '[') + std::string(200000, ']');
    CHECK(!interactionFromJson(R"({"if_true": [{"osc_destination": "h:1", "osc_arguments": [)" + deep + "]}]}"));
    CHECK(!interactionFromJson(R"({"xy_y": {"junk": )" + deep + "}}"));
    CHECK(!graphFromJson(R"({"version": 1, "nodes": [], "edges": [], "junk": )" + deep + "}"));
    std::string nested = "1";
    for (std::size_t i = 0; i + 1 < kMaxDepth; ++i) nested = "[" + nested + "]";
    CHECK(interactionFromJson(R"({"junk": )" + nested + "}")); // at the limit: read
    CHECK(!interactionFromJson(R"({"junk": [)" + nested + "]}"));
}

// The graph
void graph()
{
    Graph graph;
    Interaction filterSettings;
    filterSettings.filters = {times(2)};
    graph.nodes = {{1, Kind::Source, {}}, {2, Kind::Filter, filterSettings}, {3, Kind::Destination, {}}, {4, Kind::Destination, {}}};
    CHECK(graph.connect(1, 2) && graph.connect(2, 3) && graph.connect(2, 4)); // shared filter fan-out
    const std::size_t edges = graph.edges.size();
    CHECK(!graph.connect(2, 2) && graph.edges.size() == edges); // a cycle refused, nothing changed
    CHECK(!graph.connect(1, 3));                               // an ambiguous destination
    CHECK(!graph.connect(1, 2));                               // a cable twice
    CHECK(!graph.connect(999, 2));                             // a missing end
    GraphProcessor processor;
    CHECK(processor.configure(graph));
    processor.step(1.0 / 60);
    CHECK(!processor.value(3)); // a source that gave nothing writes nothing
    processor.input(1, .25);
    processor.step(1.0 / 60);
    CHECK(processor.value(3) == .5 && processor.value(4) == .5); // the shared result reaches both destinations
    graph.nodes.push_back({5, Kind::Source, {}});
    graph.nodes.push_back({6, Kind::Add, {}});
    graph.nodes.push_back({7, Kind::Destination, {}});
    CHECK(graph.connect(2, 6) && graph.connect(5, 6) && graph.connect(6, 7));
    CHECK(processor.configure(graph));
    processor.input(1, .25);
    processor.input(5, .1);
    processor.step(.01);
    CHECK(processor.value(7) && std::abs(*processor.value(7) - .6) < 1e-9);

    const auto restored = graphFromJson(toJson(graph));
    CHECK(restored && restored->nodes.size() == graph.nodes.size() && restored->edges.size() == graph.edges.size());
    std::string broken = toJson(graph);
    broken.replace(broken.find("\"version\":1"), 11, "\"version\":99");
    std::string why;
    CHECK(!graphFromJson(broken, &why) && !why.empty());
    CHECK(!graphFromJson(R"({"version":1,"nodes":[{"id":"1","kind":0},{"id":"1","kind":2}],"edges":[]})", &why));
    CHECK_EQ(why, std::string("Duplicate or zero node ID"));

    // A shared filter that moves by itself advances once a frame, not once a destination
    graph.nodes[1].settings.filters = {Stage::made(filter::Kind::Damper)};
    Processor reference;
    CHECK(processor.configure(graph));
    for (int frame = 0; frame < 60; ++frame) {
        const double input = frame < 10 ? 0 : 1;
        processor.input(1, input);
        reference.input(graph.nodes[1].settings, input);
        const auto expected = reference.step(graph.nodes[1].settings, 1.0 / 60);
        processor.step(1.0 / 60);
        CHECK(processor.value(3) == expected && processor.value(4) == expected);
    }
    const auto held = processor.value(3);
    graph.nodes.push_back({100, Kind::Source, {}});
    CHECK(processor.configure(graph) && processor.value(3) == held); // an unrelated edit keeps the history

    Graph mixGraph;
    mixGraph.nodes = {{1, Kind::Source, {}}, {2, Kind::Source, {}}, {3, Kind::Mix, {}, .25}};
    CHECK(mixGraph.connect(1, 3) && mixGraph.connect(2, 3));
    for (Kind kind : {Kind::Add, Kind::Multiply, Kind::Minimum, Kind::Maximum, Kind::Mix, Kind::Select}) {
        mixGraph.nodes[2].kind = kind;
        CHECK(processor.configure(mixGraph));
        processor.input(1, 2);
        processor.input(2, 4);
        processor.step(.01);
        const double expected = kind == Kind::Add ? 6 : kind == Kind::Multiply ? 8 : kind == Kind::Maximum ? 4 : kind == Kind::Mix ? 2.5 : 2;
        CHECK(processor.value(3) == expected);
    }
    mixGraph.nodes[2].kind = Kind::Select;
    mixGraph.nodes[2].selectedInput = 1;
    mixGraph.edges.erase(mixGraph.edges.begin());
    CHECK(processor.configure(mixGraph));
    processor.input(2, 4);
    processor.step(.01);
    CHECK(processor.value(3) == 4.0); // B stays B once A is gone
    mixGraph.edges = {{1, 3, 0}};
    mixGraph.nodes[2].selectedInput = 0;
    CHECK(processor.configure(mixGraph));
    processor.input(1, 7);
    processor.step(.01);
    CHECK(processor.value(3) == 7.0);
    mixGraph.nodes[2].selectedInput = 1;
    CHECK(processor.configure(mixGraph));
    processor.step(.01);
    CHECK(!processor.value(3)); // an unconnected selection: no stale value

    Graph toggle;
    Interaction toggleSettings;
    toggleSettings.filters = {Stage::made(filter::Kind::Toggle)};
    toggle.nodes = {{1, Kind::Source, {}}, {2, Kind::Filter, toggleSettings}, {3, Kind::Destination, {}}};
    CHECK(toggle.connect(1, 2) && toggle.connect(2, 3) && processor.configure(toggle));
    for (double value : {1., 0., 1., 0.}) {
        processor.clearEvent();
        processor.input(1, value);
        processor.step(0, true);
    }
    processor.step(1. / 60);
    CHECK(processor.value(3) == 0.); // two presses in a frame toggle twice
}

void detector()
{
    OnsetDetector d;
    OnsetFlux flux;
    CHECK(d.step(flux, 40, 200, 0.5, 0.08, 0.01) == 0); // no analysis yet
    flux.newest = 1;
    CHECK(d.step(flux, 40, 200, 0.5, 0.08, 0.01) == 0); // starts at the newest hop
    // Quiet, then a sharp rise in the low bands: a hit
    double heard = 0;
    for (std::uint64_t hop = 2; hop < 600; ++hop) {
        flux.newest = hop;
        auto &row = flux.flux[std::size_t(hop % onset::kHistory)];
        row.fill(hop == 500 ? 6.f : 0.01f);
        heard = std::max(heard, d.step(flux, 40, 200, 0.5, 0.08, double(onset::kHop) / flux.rate));
    }
    CHECK(heard > 0.1);
}

} // namespace

int main()
{
    holders();
    conditions();
    matching();
    chain();
    json();
    graph();
    detector();
    return pxs_test::finish("interaction");
}
