// What a show keeps of its sequences: every kind of step through JSON and back, the profiles read with the sequences, a fade resolved over
// its profile, ids given once, a document read leniently and refused past a limit.
#include <pxs/core/sequence/document.h>

#include "check.h"

#include <cmath>
#include <limits>
#include <set>
#include <string>

using namespace pxs::core;
using namespace pxs::core::sequence;

namespace {

Step snapshot(std::uint64_t id)
{
    Step s;
    s.snapshot = id;
    return s;
}

Step everySnapshotField()
{
    Step s = snapshot(12);
    s.description = "intro \xc3\xa9";
    s.fade.seconds = 3;
    s.fade.mode = StepFade::Mode::Scale;
    s.fade.modeSet = true;
    s.fade.curve = 2;
    s.fade.profile = 7;
    StepFade::Rule r;
    r.time = 2;
    r.delay = 0.5;
    r.curve = 3;
    r.anchor = 1;
    r.offset = -0.25;
    s.fade.rules["layer:1/opacity"] = r;
    StepFade::Rule c;
    c.curve = 4;
    s.fade.rules["*/cat:color"] = c;
    s.preWait = 1.5;
    s.postWait = 0.25;
    s.quantize = 4;
    s.next = Continue::AutoFollow;
    s.at = 12.5;
    s.open = false;
    s.folder = 99;
    return s;
}

// Everything a step writes is what it reads back; the runtime id is not written
void roundTrip(const Step &in, const char *what)
{
    const std::string text = toJson(in);
    const auto out = stepFromJson(text);
    CHECK(out.has_value());
    if (!out) return;
    CHECK_EQ(toJson(*out), text);
    if (toJson(*out) != text) std::fprintf(stderr, "  in %s\n", what);
}

void steps()
{
    roundTrip(snapshot(5), "snapshot");
    roundTrip(everySnapshotField(), "snapshot, every field");
    const auto back = stepFromJson(toJson(everySnapshotField()));
    CHECK(back && back->snapshot == 12);
    CHECK(back && back->fade == everySnapshotField().fade);
    CHECK(back && back->preWait == 1.5 && back->postWait == 0.25 && back->quantize == 4 && back->at == 12.5);
    CHECK(back && back->next == Continue::AutoFollow && !back->open && back->folder == 99);
    CHECK(back && back->description == "intro \xc3\xa9");

    Step preset;
    preset.preset = 21;
    preset.fade.seconds = 1;
    preset.presetOverrides.fade = 2;
    preset.presetOverrides.values["/a/b"] = "[1.5]";
    preset.presetOverrides.times["/a/b"] = 0.5;
    roundTrip(preset, "preset");
    const auto p = stepFromJson(toJson(preset));
    CHECK(p && p->preset == 21 && p->presetOverrides.values.count("/a/b") && p->presetOverrides.timeAt("/a/b") == 0.5);

    Step call;
    call.sequence = 31;
    roundTrip(call, "sequence");
    CHECK(stepFromJson(toJson(call))->sequence == 31);

    for (int a = 0; a <= 6; ++a) {
        Step t;
        t.timeline = 40 + std::uint64_t(a);
        t.action = timeline::Action(a);
        t.seekTime = 2.5;
        t.speed = 1.5;
        t.loop = timeline::Loop::PingPong;
        t.repeat = 3;
        roundTrip(t, "timeline");
        const auto r = stepFromJson(toJson(t));
        CHECK(r && r->timeline == t.timeline && r->action == t.action);
        // Only what the action reads is kept
        CHECK(r && (t.action == timeline::Action::Seek) == (r->seekTime == 2.5));
        CHECK(r && (t.action == timeline::Action::Speed) == (r->speed == 1.5));
        CHECK(r && (t.action == timeline::Action::LoopMode) == (r->loop == timeline::Loop::PingPong && r->repeat == 3));
    }

    Step group;
    group.description = "group";
    group.preWait = 0.5;
    Step a1 = snapshot(51);
    a1.preWait = 0.1;
    Step a2;
    a2.timeline = 52;
    a2.action = timeline::Action::Seek;
    a2.seekTime = 9;
    group.actions = {a1, a2};
    roundTrip(group, "group");
    const auto g = stepFromJson(toJson(group));
    CHECK(g && g->actions.size() == 2 && g->snapshot == 0 && g->actions[0].snapshot == 51 && g->actions[1].seekTime == 9);
    CHECK(g && g->preWait == 0.5);
}

void oneLevel()
{
    // A group inside a group is not read (one level), and a step of a group neither follows nor has a timecode of its own
    const char *nested = R"({"kind":"group","steps":[{"kind":"group","steps":[{"kind":"snapshot","id":"1"}]},
        {"kind":"snapshot","id":"2","follow":true,"at":5}]})";
    const auto s = stepFromJson(nested);
    CHECK(s && s->actions.size() == 2);
    CHECK(s && s->actions[0].actions.empty());
    CHECK(s && s->actions[1].next == Continue::Wait && s->actions[1].at == -1);
    std::string many = R"({"kind":"group","steps":[)";
    for (std::size_t i = 0; i < kMaxGroup + 10; ++i) many += std::string(i ? "," : "") + R"({"kind":"snapshot","id":"1"})";
    many += "]}";
    CHECK_EQ(stepFromJson(many)->actions.size(), kMaxGroup);
}

void groupMembers()
{
    // A step of a group neither follows nor has a timecode of its own, and a group holds no group: written as it is read (the fuzzer found a
    // document that did not read back the same)
    Step group;
    Step member = snapshot(1);
    member.next = Continue::AutoFollow;
    member.at = 3;
    Step nested = snapshot(2);
    nested.actions = {snapshot(3)};
    group.actions = {member, nested};
    const std::string text = toJson(group);
    CHECK(text.find("follow") == std::string::npos && text.find("\"at\"") == std::string::npos);
    const auto back = stepFromJson(text);
    CHECK(back && back->actions.size() == 2 && back->actions[0].next == Continue::Wait && back->actions[0].at == -1);
    CHECK(back && back->actions[1].actions.empty() && back->actions[1].snapshot == 2);
    CHECK(back && toJson(*back) == text);
}

void lenient()
{
    CHECK(!stepFromJson("not json"));
    CHECK(!stepFromJson("[1,2]"));
    const auto empty = stepFromJson("{}");
    CHECK(empty && empty->snapshot == 0 && empty->preWait == 0 && empty->open && empty->at == -1);
    // A wrong type is the default; a number past its range is clamped; an id is a string of digits
    const auto s = stepFromJson(R"({"kind":"snapshot","id":12,"pre_wait":"soon","post_wait":99999,"quantize":-3,"at":-7,"description":5,
        "fade":{"seconds":1e9,"curve":999,"mode":"sideways","rules":{"a":{"time":5000,"anchor":9,"offset":-1e9},"b":{},"c":3}}})");
    CHECK(s && s->snapshot == 0);
    CHECK(s && s->preWait == 0 && s->postWait == kMaxSeconds && s->quantize == 0 && s->at == -1 && s->description.empty());
    CHECK(s && s->fade.seconds == kMaxSeconds && s->fade.curve == 255 && s->fade.mode == StepFade::Mode::Follow && !s->fade.modeSet);
    CHECK(s && s->fade.rules.size() == 1); // "b" and "c" say nothing
    CHECK(s && s->fade.rules.at("a").time == kMaxSeconds && s->fade.rules.at("a").anchor == 2 && s->fade.rules.at("a").offset == -kMaxSeconds);
    const auto t = stepFromJson(R"({"kind":"timeline","id":"3","action":"unknown","speed":99,"time":-4,"loop":"x","repeat":-1})");
    CHECK(t && t->timeline == 3 && t->action == timeline::Action::Play && t->speed == 10 && t->seekTime == 0 && t->loop == timeline::Loop::Loop && t->repeat == 0);
    CHECK(stepFromJson(R"({"kind":"snapshot","id":"12abc"})")->snapshot == 0);
    CHECK(stepFromJson(R"({"kind":"snapshot","id":"18446744073709551615"})")->snapshot == std::numeric_limits<std::uint64_t>::max());
    CHECK(stepFromJson(R"({"kind":"snapshot","id":"18446744073709551616"})")->snapshot == 0); // too big for 64 bits
}

Document show()
{
    Document d;
    Sequence a;
    a.id = 1;
    a.name = "Main";
    a.loop = true;
    a.beats = true;
    a.tracking = false;
    a.editMode = true;
    a.closedFolders = {99, 100};
    a.clockLayer = 5;
    a.clockParam = "tc/position";
    a.steps = {snapshot(11), everySnapshotField()};
    Step call;
    call.sequence = 31;
    a.steps.push_back(call);
    Sequence b;
    b.id = 2;
    b.name = "Rappel \xc3\xa9";
    b.steps = {snapshot(1)};
    Sequence c;
    c.id = 3;
    c.name = "Empty";
    d.sequences = {a, b, c};
    TimingProfile slow;
    slow.id = 7;
    slow.name = "Slow";
    slow.fade.seconds = 2;
    slow.fade.mode = StepFade::Mode::Scale;
    slow.fade.curve = 1;
    StepFade::Rule r;
    r.time = 1;
    r.offset = 0.5;
    slow.fade.rules["layer:2/x"] = r;
    TimingProfile plain;
    plain.id = 8;
    plain.name = "Plain";
    d.profiles = {slow, plain};
    return d;
}

void document()
{
    const Document in = show();
    const std::string text = toJson(in);
    const auto out = documentFromJson(text);
    CHECK(out.has_value());
    if (!out) return;
    CHECK_EQ(toJson(*out), text);
    CHECK_EQ(out->sequences.size(), 3u);
    CHECK_EQ(out->profiles.size(), 2u);
    const Sequence &a = out->sequences[0];
    CHECK(a.id == 1 && a.name == "Main" && a.loop && a.beats && !a.tracking && a.editMode);
    CHECK(a.closedFolders == std::vector<std::uint64_t>({99, 100}));
    CHECK(a.clockLayer == 5 && a.clockParam == "tc/position");
    CHECK_EQ(a.steps.size(), 3u);
    CHECK(out->sequences[1].name == "Rappel \xc3\xa9");
    CHECK(out->profiles[0] == in.profiles[0]);
    CHECK(out->profiles[1].name == "Plain" && out->profiles[1].fade.isDefault());

    CHECK(!documentFromJson("nope"));
    CHECK(!documentFromJson("[]"));
    const auto none = documentFromJson("{}");
    CHECK(none && none->sequences.empty() && none->profiles.empty());
}

void ids()
{
    // Missing and repeated ids get new ones above every id the document names, a sequence a step starts included: the id of a sequence
    // that is not there stays free
    const char *doc = R"({"sequences":[
        {"id":"4","steps":[{"kind":"sequence","id":"9"}]},
        {"id":"4","name":"again"},
        {"name":"none"},
        {"id":"0"}],
        "profiles":[{"id":"3","name":"x"},{"id":"3","name":"twice"},{"name":"no id"},{"id":"0"}]})";
    const auto d = documentFromJson(doc);
    CHECK(d && d->sequences.size() == 4);
    if (!d) return;
    CHECK_EQ(d->sequences[0].id, 4u);
    std::set<std::uint64_t> seen;
    for (const Sequence &s : d->sequences) {
        CHECK(s.id != 0);
        CHECK(seen.insert(s.id).second);
        if (&s != &d->sequences[0]) CHECK(s.id > 9); // never 9, which a step still names
    }
    CHECK_EQ(d->profiles.size(), 1u);
    CHECK(d->profiles[0].id == 3 && d->profiles[0].name == "x");
}

void profiles()
{
    std::vector<TimingProfile> list;
    TimingProfile p;
    p.id = 7;
    p.fade.seconds = 4;
    p.fade.mode = StepFade::Mode::Scale;
    p.fade.curve = 2;
    StepFade::Rule base;
    base.time = 1;
    base.delay = 0.5;
    p.fade.rules["k"] = base;
    p.fade.rules["only"] = base;
    list.push_back(p);

    StepFade own;
    own.profile = 7;
    StepFade r = resolved(own, list); // says nothing: the profile's
    CHECK(r.seconds == 4 && r.mode == StepFade::Mode::Scale && r.curve == 2 && r.profile == 0 && !r.modeSet);
    CHECK(r.rules.size() == 2);

    own.seconds = 9;
    own.curve = 5;
    own.mode = StepFade::Mode::Follow;
    own.modeSet = true; // Follow said: its own, over the profile's Scale
    StepFade::Rule mine;
    mine.time = 3; // changes the time only: the delay is the profile's
    own.rules["k"] = mine;
    r = resolved(own, list);
    CHECK(r.seconds == 9 && r.curve == 5 && r.mode == StepFade::Mode::Follow);
    CHECK(r.rules.at("k").time == 3 && r.rules.at("k").delay == 0.5);
    CHECK(r.rules.at("only").time == 1);

    StepFade lost;
    lost.profile = 99; // a profile that is not there: the step's own, alone
    lost.seconds = 2;
    r = resolved(lost, list);
    CHECK(r.seconds == 2 && r.profile == 0 && r.rules.empty());
    CHECK(resolved(StepFade(), list).isDefault());
}

void limits()
{
    std::string doc = R"({"sequences":[)";
    for (std::size_t i = 0; i <= kMaxSequences; ++i) doc += std::string(i ? "," : "") + "{}";
    doc += "]}";
    CHECK(!documentFromJson(doc)); // past the limit: refused
    std::string deep = "{\"sequences\":";
    for (int i = 0; i < 200; ++i) deep += "[";
    CHECK(!documentFromJson(deep)); // nested too deep, and not even JSON
    std::string steps = R"({"sequences":[{"steps":[)";
    for (std::size_t i = 0; i < kMaxSteps + 5; ++i) steps += std::string(i ? "," : "") + "{}";
    steps += "]}]}";
    const auto d = documentFromJson(steps);
    CHECK(d && d->sequences.size() == 1 && d->sequences[0].steps.size() == kMaxSteps); // a long list is cut, not refused
}

} // namespace

// The largest id there is, and sequences with none: each still gets one, none twice, none 0
static void idsPastTheLargest()
{
    const auto d = documentFromJson(R"({"sequences":[{"id":"18446744073709551615"},{"id":"1"},{},{}]})");
    CHECK(d.has_value());
    if (!d) return;
    std::set<std::uint64_t> ids;
    for (const auto &s : d->sequences) ids.insert(s.id);
    CHECK(ids.size() == 4 && !ids.count(0));
}

int main()
{
    idsPastTheLargest();
    steps();
    oneLevel();
    groupMembers();
    lenient();
    document();
    ids();
    profiles();
    limits();
    return pxs_test::finish("sequence_document");
}
