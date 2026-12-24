// A show saved and read again, and the documents that are refused.
#include "check.h"

#include <pxs/core/scenario/document.h>

#include <nlohmann/json.hpp>

#include <functional>

using namespace pxs::core;
using namespace pxs::core::scenario;
using Json = nlohmann::json;

namespace {

Document show()
{
    Document d;
    for (const Id id : {Id(1), Id(2)}) {
        animation::Animation a;
        a.id = id;
        a.name = "T" + std::to_string(id);
        d.timelines.emplace(id, a);
    }
    d.current = 2;
    d.nextId = 9;
    d.nextPreset = 5;
    Document::NamedRule launch;
    launch.name = "Launch";
    launch.scene = "Act 1";
    launch.source = {3, "/gain"};
    launch.timeline = 1;
    launch.other = 2;
    launch.mode = Mode::After;
    launch.retrigger = Retrigger::Queue;
    launch.edge = Edge::Falling;
    launch.threshold = 0.25;
    launch.cooldown = 50;
    launch.position = Document::Point{12.5, -3};
    Document::NamedRule relay;
    relay.source = {3, "/a"};
    relay.target = {kVariableHolder, "7"};
    d.rules = {launch, relay};
    Document::Variable v;
    v.id = 7;
    v.name = "Hold é";
    v.source = {3, "/a"};
    v.mapping = true;
    v.clamp = false;
    v.outputHigh = 10;
    v.smoothing = 200;
    d.variables = {v};
    Document::Preset p;
    p.id = 4;
    p.name = "Warm";
    p.scope = CaptureScope::Mode::Custom;
    p.entries = {{{3, "/gain"}, 0.5}};
    p.timing.fade = 2;
    p.timing.values["/3/gain"] = "[0.5]"; // the entries say it: not saved
    d.presets = {p};
    d.positions[1] = {4, 5};
    d.session.append({0, {3, "/gain"}, 0.1});
    d.session.append({40, {3, "/gain"}, 0.9});
    d.sessionTimelines[1] = 1.5;
    d.sessionValues[{3, "/gain"}] = 0.1;
    return d;
}

void roundTrip()
{
    const std::string saved = toJson(show());
    const auto back = documentFromJson(saved);
    CHECK(back && toJson(*back) == saved);
    if (!back) return;
    CHECK(back->timelines.size() == 2 && back->current == 2 && back->nextId == 9 && back->nextPreset == 5);
    const auto &rule = back->rules.at(0);
    CHECK(static_cast<const Rule &>(rule) == show().rules[0] && rule.name == "Launch" && rule.scene == "Act 1");
    CHECK(rule.position == Document::Point({12.5, -3}) && !back->rules.at(1).position);
    const auto &variable = back->variables.at(0);
    CHECK(static_cast<const Reading &>(variable) == show().variables[0] && variable.name == "Hold é" && variable.source == Address({3, "/a"}));
    const auto &preset = back->presets.at(0);
    CHECK(preset.id == 4 && preset.scope == CaptureScope::Mode::Custom && preset.timing.fade == 2 && preset.timing.values.empty());
    CHECK(preset.entries.size() == 1 && preset.entries[0].target == Address({3, "/gain"}) && preset.entries[0].value == 0.5);
    CHECK(back->session.samples().size() == 2 && back->session.samples()[1].offset == 40 && back->sessionTimelines.at(1) == 1.5);
    CHECK(back->positions.at(1) == Document::Point({4, 5}) && back->sessionValues.size() == 1);
    CHECK(documentFromJson(toJson(Document{})));
}

void refused()
{
    const Json good = Json::parse(toJson(show()));
    const auto reads = [&](const std::function<void(Json &)> &change) {
        Json other = good;
        change(other);
        return documentFromJson(other.dump()).has_value();
    };
    CHECK(reads([](Json &) {}));
    CHECK(!documentFromJson("") && !documentFromJson("[]") && !documentFromJson("{}") && !documentFromJson(std::string(100000, '[')));
    CHECK(!reads([](Json &d) { d["version"] = 1; }));
    for (const char *key : {"timelines", "sequences", "triggers", "presets", "variables", "positions", "session", "nextPresetId"})
        CHECK(!reads([&](Json &d) { d.erase(key); }));
    CHECK(!reads([](Json &d) { d["timelines"].push_back(d["timelines"][0]); })); // one id twice
    // The rules
    CHECK(!reads([](Json &d) { d["triggers"][0]["timeline"] = "3"; }));   // no such timeline
    CHECK(!reads([](Json &d) { d["triggers"][0]["timeline"] = "01"; }));
    CHECK(!reads([](Json &d) { d["triggers"][0]["mode"] = 3; }));
    CHECK(!reads([](Json &d) { d["triggers"][0]["position"] = {1}; }));
    CHECK(!reads([](Json &d) { d["triggers"][0]["source"]["path"] = ""; }));
    CHECK(!reads([](Json &d) { d["triggers"][1]["target"] = d["triggers"][1]["source"]; })); // it feeds itself
    CHECK(reads([](Json &d) { d["triggers"][0]["debounce"] = 1e6; }) && !reads([](Json &d) { d["triggers"][1].erase("target"); }));
    // The variables
    for (const auto &[key, value] : {std::pair<const char *, Json>{"id", "1"}, {"id", "0"}, {"name", ""}, {"smoothing", 60001}, {"inputHigh", 0}})
        CHECK(!reads([&, k = key, v = value](Json &d) { d["variables"][0][k] = v; }));
    CHECK(!reads([](Json &d) { d["variables"][0]["source"]["device"] = std::to_string(kTimelineHolder); }));
    CHECK(!reads([](Json &d) { d["variables"].push_back(d["variables"][0]); }));
    CHECK(!reads([](Json &d) { d["variables"][0]["id"] = std::to_string(kTimelineHolder - 2); })); // no id left after it
    // The presets
    CHECK(!reads([](Json &d) { d["presets"].push_back(d["presets"][0]); }) && !reads([](Json &d) { d["nextPresetId"] = "4"; }));
    CHECK(!reads([](Json &d) { d["presets"][0]["entries"][0]["value"] = "1"; }));
    // The session and the graph
    CHECK(!reads([](Json &d) { std::swap(d["session"]["samples"][0], d["session"]["samples"][1]); })); // out of order
    CHECK(!reads([](Json &d) { d["session"]["samples"][0][0] = 0.5; }) && !reads([](Json &d) { d["session"]["baseline"][0][0] = "8"; }));
    CHECK(!reads([](Json &d) { d["session"]["initialValues"][0][1] = ""; }) && !reads([](Json &d) { d["positions"][0][0] = "8"; }));
}

// The ids go on after the largest there is, and the timeline shown is one that is there
void repaired()
{
    Json d = Json::parse(toJson(show()));
    d["nextId"] = "1";
    d["current"] = "77";
    const auto back = documentFromJson(d.dump());
    CHECK(back && back->nextId == 8 && back->current == 1);
}

// A cue of a preset that was never made
void unknownPreset()
{
    auto d = show();
    sequence::Sequence list;
    list.steps.emplace_back().preset = 4;
    d.sequences.sequences = {list};
    CHECK(documentFromJson(toJson(d)));
    d.sequences.sequences[0].steps[0].preset = 5;
    CHECK(!documentFromJson(toJson(d)));
}

// What a show plays but not as meant: each once, in the order of the cues, then of the rules
void reviewed()
{
    Document d;
    for (const Id id : {Id(1), Id(2)}) {
        animation::Animation a;
        a.id = id;
        a.tracks.emplace_back();
        a.tracks.back().holder = 7;
        a.tracks.back().path = "/gain";
        d.timelines.emplace(id, a);
    }
    d.variables.emplace_back().id = 3;
    d.presets.emplace_back().id = 4;
    const auto play = [](Id timeline) {
        sequence::Step step;
        step.timeline = timeline;
        return step;
    };
    sequence::Sequence list;
    list.name = "Main";
    list.steps.push_back(play(1));
    list.steps[0].scene = "Act 1";
    list.steps[0].control.holds = {3, 0, 0};
    list.steps[0].control.weight = 3;
    d.sequences.sequences = {list};
    auto &rule = d.rules.emplace_back();
    rule.name = "Launch";
    rule.scene = "Act 1";
    rule.timeline = 2;
    CHECK(review(d).empty());

    auto &steps = d.sequences.sequences[0].steps;
    steps[0].control.holds = {3, 9, 0};
    steps[0].actions = {play(1), play(2), play(8)};
    auto &empty = steps.emplace_back();
    empty.control.weight = 3;
    empty.control.release.mode = sequence::CueRelease::Mode::Preset;
    empty.control.release.snapshot = 5;
    steps.emplace_back().preset = 6;
    d.rules[0].scene = "Act 2";
    d.rules[0].other = 8;
    using Kind = Issue::Kind;
    const std::vector<Issue> expected{
        {Kind::MissingVariable, "Main", 1, 9, ""},    {Kind::SharedTarget, "Main", 1, 2, "/gain"},
        {Kind::MissingTimeline, "Main", 1, 8, ""},    {Kind::MissingReleasePreset, "Main", 2, 5, ""},
        {Kind::NoAction, "Main", 2, 0, ""},           {Kind::WeightWithoutPlay, "Main", 2, 0, ""},
        {Kind::MissingPreset, "Main", 3, 6, ""},      {Kind::UnusedScene, "Launch", 0, 0, "Act 2"},
        {Kind::MissingTimeline, "Launch", 0, 8, ""}};
    CHECK(review(d) == expected);
}

} // namespace

int main()
{
    roundTrip();
    refused();
    repaired();
    unknownPreset();
    reviewed();
    return pxs_test::finish("scenario_document");
}
