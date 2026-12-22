#include <pxs/core/sequence/document.h>

#include "json_bounded.h"
#include "json_read.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>

namespace pxs::core::sequence {

namespace {

using jsonread::Json;

constexpr int kDocumentVersion = 1;

// An id in a file: a string of digits (0 when it is not one)
std::uint64_t idOf(const Json &v)
{
    if (!v.is_string()) return 0;
    const std::string &s = v.get_ref<const std::string &>();
    std::uint64_t out = 0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc() && end == s.data() + s.size() ? out : 0;
}
std::uint64_t idOf(const Json &o, const char *k) { return idOf(jsonread::member(o, k)); }
Json idJson(std::uint64_t id) { return std::to_string(id); }

double clampedNumber(const Json &o, const char *k, double def, double lo, double hi)
{
    return std::clamp(jsonread::finite(jsonread::number(o, k, def), def), lo, hi);
}
int clampedInt(const Json &o, const char *k, int def, int lo, int hi) { return std::clamp(jsonread::integer(o, k, def), lo, hi); }

const char *modeKey(StepFade::Mode m)
{
    return m == StepFade::Mode::Scale ? "scale" : m == StepFade::Mode::Uniform ? "uniform" : "follow";
}

const char *const kActionKeys[] = {"play", "pause", "stop", "rewind", "seek", "loop_mode", "speed"};
const char *const kLoopKeys[] = {"once", "loop", "pingpong"};

// ---- fades

Json writeRules(const std::map<std::string, StepFade::Rule> &rules)
{
    Json out = Json::object();
    for (const auto &[key, rule] : rules) {
        if (rule.isEmpty()) continue;
        Json r = Json::object();
        if (rule.time >= 0) r["time"] = rule.time;
        if (rule.delay >= 0) r["delay"] = rule.delay;
        if (rule.curve >= 0) r["curve"] = rule.curve;
        if (rule.anchor >= 0) r["anchor"] = rule.anchor;
        if (rule.offset != 0) r["offset"] = rule.offset;
        out[key] = std::move(r);
    }
    return out;
}

std::map<std::string, StepFade::Rule> readRules(const Json &rules)
{
    std::map<std::string, StepFade::Rule> out;
    if (!rules.is_object()) return out;
    for (auto it = rules.begin(); it != rules.end() && out.size() < kMaxRules; ++it) {
        StepFade::Rule rule;
        if (it->is_object()) {
            rule.time = clampedNumber(*it, "time", -1, -1, kMaxSeconds);
            rule.delay = clampedNumber(*it, "delay", -1, -1, kMaxSeconds);
            rule.curve = clampedInt(*it, "curve", -1, -1, 255);
            rule.anchor = clampedInt(*it, "anchor", -1, -1, 2);
            rule.offset = clampedNumber(*it, "offset", 0, -kMaxSeconds, kMaxSeconds);
        }
        if (!rule.isEmpty()) out[it.key()] = rule;
    }
    return out;
}

// What a fade says, only what it sets: a step's, a profile's
Json writeFade(const StepFade &f)
{
    Json o = Json::object();
    if (f.seconds >= 0) o["seconds"] = f.seconds;
    if (f.mode != StepFade::Mode::Follow || f.modeSet) o["mode"] = modeKey(f.mode);
    if (f.curve >= 0) o["curve"] = f.curve;
    if (f.profile) o["profile"] = idJson(f.profile);
    const Json rules = writeRules(f.rules);
    if (!rules.empty()) o["rules"] = rules;
    return o;
}

StepFade readFade(const Json &o)
{
    StepFade f;
    if (!o.is_object()) return f;
    f.seconds = clampedNumber(o, "seconds", -1, -1, kMaxSeconds);
    const std::string mode = jsonread::text(o, "mode");
    f.mode = mode == "scale" ? StepFade::Mode::Scale : mode == "uniform" ? StepFade::Mode::Uniform : StepFade::Mode::Follow;
    f.modeSet = mode == "follow" || f.mode != StepFade::Mode::Follow; // "follow" said: its own, over a profile's
    f.curve = clampedInt(o, "curve", -1, -1, 255);
    f.profile = idOf(o, "profile");
    f.rules = readRules(jsonread::member(o, "rules"));
    return f;
}

// ---- steps

enum class Kind { Snapshot, Preset, Timeline, Sequence, Group };

// A group has one level: what a group holds is never one itself
Kind kindOf(const Step &st, bool inGroup)
{
    if (!st.actions.empty() && !inGroup) return Kind::Group;
    if (st.sequence) return Kind::Sequence;
    if (st.preset) return Kind::Preset;
    if (st.timeline) return Kind::Timeline;
    return Kind::Snapshot;
}

const char *kindKey(Kind k)
{
    switch (k) {
    case Kind::Preset: return "preset";
    case Kind::Timeline: return "timeline";
    case Kind::Sequence: return "sequence";
    case Kind::Group: return "group";
    default: return "snapshot";
    }
}

Json writeStep(const Step &st, bool inGroup)
{
    const Kind kind = kindOf(st, inGroup);
    Json o = Json::object();
    o["kind"] = kindKey(kind);
    if (!st.scene.empty()) o["scene"] = st.scene;
    if (!st.section.empty()) o["section"] = st.section;
    if (!st.group.empty()) o["group"] = st.group;
    const auto &release = st.control.release;
    if (release != CueRelease{}) {
        o["release"] = int(release.mode);
        o["releaseSeconds"] = release.seconds;
        o["releaseSnapshot"] = idJson(release.snapshot);
    }
    if (st.control.controlled()) {
        for (size_t i = 0; i < 3; ++i) o["hold" + std::to_string(i)] = idJson(st.control.holds[i]);
        o["weight"] = idJson(st.control.weight);
        o["depth"] = st.control.depth;
    }
    switch (kind) {
    case Kind::Snapshot: o["id"] = idJson(st.snapshot); break;
    case Kind::Preset: o["id"] = idJson(st.preset); break;
    case Kind::Sequence: o["id"] = idJson(st.sequence); break;
    case Kind::Timeline:
        o["id"] = idJson(st.timeline);
        o["action"] = kActionKeys[std::clamp(int(st.action), 0, 6)];
        if (st.action == timeline::Action::Seek) o["time"] = st.seekTime;
        if (st.action == timeline::Action::Speed) o["speed"] = st.speed;
        if (st.action == timeline::Action::LoopMode) {
            o["loop"] = kLoopKeys[std::clamp(int(st.loop), 0, 2)];
            if (st.repeat > 0) o["repeat"] = st.repeat;
        }
        break;
    case Kind::Group: break;
    }
    if (!st.description.empty()) o["description"] = st.description;
    if (kind == Kind::Snapshot || kind == Kind::Preset) {
        const Json fade = writeFade(st.fade);
        if (!fade.empty()) o["fade"] = fade;
    }
    if (kind == Kind::Preset && (!st.presetOverrides.isEmpty() || !st.presetOverrides.times.empty() || !st.presetOverrides.delays.empty() ||
                                 !st.presetOverrides.curves.empty())) {
        const Json overrides = jsonbound::parseBounded(st.presetOverrides.toJson());
        if (overrides.is_object()) o["overrides"] = overrides;
    }
    if (st.preWait > 0) o["pre_wait"] = st.preWait;
    if (st.postWait > 0) o["post_wait"] = st.postWait;
    if (st.quantize > 0) o["quantize"] = st.quantize;
    if (!inGroup) { // a step of a group neither follows nor has a timecode of its own: its group does
        if (st.next == Continue::AutoFollow) o["follow"] = true;
        if (st.at >= 0) o["at"] = st.at;
    }
    if (!st.open) o["closed"] = true;
    if (st.folder) o["folder"] = idJson(st.folder);
    if (kind == Kind::Group && !inGroup) {
        Json steps = Json::array();
        for (const Step &s : st.actions) steps.push_back(writeStep(s, true));
        o["steps"] = std::move(steps);
    }
    return o;
}

Step readStep(const Json &so, bool inGroup)
{
    Step st;
    if (!so.is_object()) return st;
    st.scene = jsonread::text(so, "scene");
    st.section = jsonread::text(so, "section");
    st.group = jsonread::text(so, "group");
    st.control.holds = {idOf(so, "hold0"), idOf(so, "hold1"), idOf(so, "hold2")};
    st.control.release.mode = CueRelease::Mode(int(clampedNumber(so, "release", 0, 0, 3)));
    st.control.release.seconds = clampedNumber(so, "releaseSeconds", 1, .05, 120);
    st.control.release.snapshot = idOf(so, "releaseSnapshot");
    st.control.weight = idOf(so, "weight");
    st.control.depth = clampedNumber(so, "depth", 1, 0, 1);
    const std::string kind = jsonread::text(so, "kind");
    const std::uint64_t id = idOf(so, "id");
    if (kind == "preset") st.preset = id;
    else if (kind == "sequence") st.sequence = id;
    else if (kind == "timeline") st.timeline = id;
    else if (kind != "group") st.snapshot = id;
    if (st.timeline) {
        const std::string a = jsonread::text(so, "action");
        st.action = timeline::Action::Play;
        for (int i = 0; i < 7; ++i)
            if (a == kActionKeys[i]) st.action = timeline::Action(i);
        st.speed = clampedNumber(so, "speed", 1, 0, 10);
        st.seekTime = clampedNumber(so, "time", 0, 0, 1e9);
        const std::string loop = jsonread::text(so, "loop");
        st.loop = timeline::Loop::Loop;
        for (int i = 0; i < 3; ++i)
            if (loop == kLoopKeys[i]) st.loop = timeline::Loop(i);
        st.repeat = clampedInt(so, "repeat", 0, 0, 100000);
    }
    st.description = jsonread::text(so, "description");
    const bool recalls = kind != "timeline" && kind != "sequence" && kind != "group"; // a step that recalls has a fade, whether it names its content yet
    if (recalls) st.fade = readFade(jsonread::member(so, "fade"));
    if (kind == "preset") {
        const Json &overrides = jsonread::member(so, "overrides");
        if (overrides.is_object()) st.presetOverrides = tree::Preset::fromJson(overrides.dump(-1, ' ', false, Json::error_handler_t::replace));
    }
    st.preWait = clampedNumber(so, "pre_wait", 0, 0, kMaxSeconds);
    st.postWait = clampedNumber(so, "post_wait", 0, 0, kMaxSeconds);
    st.quantize = clampedNumber(so, "quantize", 0, 0, kMaxQuantize);
    st.next = jsonread::boolean(so, "follow", false) ? Continue::AutoFollow : Continue::Wait;
    const double at = clampedNumber(so, "at", -1, -1, 1e9);
    st.at = at >= 0 ? at : -1;
    st.open = !jsonread::boolean(so, "closed", false);
    st.folder = idOf(so, "folder");
    if (kind == "group" && !inGroup) { // one level only
        const Json &steps = jsonread::arrayOf(so, "steps");
        for (const Json &s : steps) {
            if (st.actions.size() >= kMaxGroup) break;
            Step action = readStep(s, true);
            action.next = Continue::Wait;
            action.at = -1;
            st.actions.push_back(std::move(action));
        }
    }
    return st;
}

// ---- sequences and the document

Json writeSequence(const Sequence &s)
{
    Json o = Json::object();
    o["id"] = idJson(s.id);
    o["name"] = s.name;
    o["loop"] = s.loop;
    o["beats"] = s.beats;
    o["tracking"] = s.tracking;
    o["edit_mode"] = s.editMode;
    if (!s.closedFolders.empty()) {
        Json closed = Json::array();
        for (std::uint64_t f : s.closedFolders) closed.push_back(idJson(f));
        o["closed_folders"] = std::move(closed);
    }
    if (!s.clockParam.empty()) o["clock"] = Json{{"layer", idJson(s.clockLayer)}, {"param", s.clockParam}};
    Json steps = Json::array();
    for (const Step &st : s.steps) steps.push_back(writeStep(st, false));
    o["steps"] = std::move(steps);
    return o;
}

Sequence readSequence(const Json &o)
{
    Sequence s;
    s.id = idOf(o, "id");
    s.name = jsonread::text(o, "name");
    s.loop = jsonread::boolean(o, "loop", false);
    s.beats = jsonread::boolean(o, "beats", false);
    s.tracking = jsonread::boolean(o, "tracking", true);
    s.editMode = jsonread::boolean(o, "edit_mode", false);
    for (const Json &f : jsonread::arrayOf(o, "closed_folders"))
        if (s.closedFolders.size() < kMaxSteps) s.closedFolders.push_back(idOf(f));
    const Json &clock = jsonread::member(o, "clock");
    if (clock.is_object()) {
        s.clockLayer = idOf(clock, "layer");
        s.clockParam = jsonread::text(clock, "param");
    }
    for (const Json &st : jsonread::arrayOf(o, "steps")) {
        if (s.steps.size() >= kMaxSteps) break;
        s.steps.push_back(readStep(st, false));
    }
    return s;
}

void noteSequenceIds(const Step &st, std::uint64_t *highest)
{
    *highest = std::max(*highest, st.sequence);
    for (const Step &a : st.actions) noteSequenceIds(a, highest);
}

} // namespace

StepFade resolved(const StepFade &own, const std::vector<TimingProfile> &profiles)
{
    StepFade f = own;
    if (f.profile) {
        const auto found = std::find_if(profiles.begin(), profiles.end(), [&](const TimingProfile &p) { return p.id == own.profile; });
        if (found != profiles.end()) {
            const StepFade &base = found->fade;
            if (f.seconds < 0) f.seconds = base.seconds;
            if (!f.modeSet) f.mode = base.mode;
            if (f.curve < 0) f.curve = base.curve;
            for (const auto &[key, rule] : base.rules) {
                StepFade::Rule merged = rule;
                const auto mine = own.rules.find(key);
                if (mine != own.rules.end()) { // what the step says of it wins, field by field
                    const StepFade::Rule &r = mine->second;
                    if (r.time >= 0) merged.time = r.time;
                    if (r.delay >= 0) merged.delay = r.delay;
                    if (r.curve >= 0) merged.curve = r.curve;
                    if (r.anchor >= 0) merged.anchor = r.anchor;
                    if (r.offset != 0) merged.offset = r.offset;
                }
                f.rules[key] = merged;
            }
        }
    }
    f.profile = 0;
    f.modeSet = false;
    return f;
}

std::string toJson(const Step &step)
{
    return writeStep(step, false).dump(-1, ' ', false, Json::error_handler_t::replace);
}

std::optional<Step> stepFromJson(std::string_view json)
{
    const Json v = jsonbound::parseBounded(json);
    if (!v.is_object()) return std::nullopt;
    return readStep(v, false);
}

std::string toJson(const Document &document)
{
    Json o = Json::object();
    o["version"] = kDocumentVersion;
    Json sequences = Json::array();
    for (const Sequence &s : document.sequences) sequences.push_back(writeSequence(s));
    o["sequences"] = std::move(sequences);
    Json profiles = Json::array();
    for (const TimingProfile &p : document.profiles) {
        Json po = writeFade(p.fade);
        po.erase("profile"); // a profile is not made of another
        po["id"] = idJson(p.id);
        po["name"] = p.name;
        profiles.push_back(std::move(po));
    }
    o["profiles"] = std::move(profiles);
    return o.dump(-1, ' ', false, Json::error_handler_t::replace);
}

std::optional<Document> documentFromJson(std::string_view json)
{
    const Json v = jsonbound::parseBounded(json);
    if (!v.is_object()) return std::nullopt;
    const Json &sequences = jsonread::arrayOf(v, "sequences");
    const Json &profiles = jsonread::arrayOf(v, "profiles");
    if (sequences.size() > kMaxSequences || profiles.size() > kMaxProfiles) return std::nullopt;
    Document d;
    std::uint64_t highest = 0;
    for (const Json &so : sequences) {
        Sequence s = readSequence(so);
        highest = std::max(highest, s.id);
        for (const Step &st : s.steps) noteSequenceIds(st, &highest);
        d.sequences.push_back(std::move(s));
    }
    std::set<std::uint64_t> taken;
    for (Sequence &s : d.sequences) { // an id each, none twice; one that is missing is not given to a sequence a step still names
        if (!s.id || !taken.insert(s.id).second) {
            do ++highest;
            while (!highest || taken.contains(highest)); // past the largest id it starts again: 0 is none
            s.id = highest;
            taken.insert(s.id);
        }
    }
    std::set<std::uint64_t> profileIds;
    for (const Json &po : profiles) {
        TimingProfile p;
        p.id = idOf(po, "id");
        if (!p.id || !profileIds.insert(p.id).second) continue;
        p.name = jsonread::text(po, "name");
        p.fade = readFade(po);
        p.fade.profile = 0;
        p.fade.modeSet = false;
        d.profiles.push_back(std::move(p));
    }
    return d;
}

} // namespace pxs::core::sequence
