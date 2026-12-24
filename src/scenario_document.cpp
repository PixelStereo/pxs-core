#include <pxs/core/scenario/document.h>

#include "json_bounded.h"
#include "json_read.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>

namespace pxs::core::scenario {

namespace {

using namespace jsonread;

std::string idText(Id id) { return std::to_string(id); }

// 0: not an id
Id idOf(const Json &value)
{
    if (!value.is_string()) return 0;
    const auto &digits = value.get_ref<const std::string &>();
    Id id = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), id);
    return error == std::errc() && end == digits.data() + digits.size() ? id : 0;
}
Id idOf(const Json &object, const char *key) { return idOf(member(object, key)); }

Json addressJson(const Address &address) { return {{"device", idText(address.device)}, {"path", address.path}}; }

Address addressOf(const Json &value)
{
    const Json &object = objectOf(value);
    return {idOf(object, "device"), text(object, "path")};
}
bool complete(const Address &address) { return address.device && !address.path.empty(); }

std::optional<Document::Point> pointOf(const Json &x, const Json &y)
{
    if (!x.is_number() || !y.is_number()) return {};
    return Document::Point{x.get<double>(), y.get<double>()};
}

template <class E> bool enumOf(const Json &object, const char *key, int count, E &to)
{
    const int value = integer(object, key, -1);
    if (value < 0 || value >= count) return false;
    to = E(value);
    return true;
}

bool readRule(const Json &r, const Document &d, Document::NamedRule &rule)
{
    if (!enumOf(r, "mode", 3, rule.mode) || !enumOf(r, "retrigger", 3, rule.retrigger) || !enumOf(r, "edge", 2, rule.edge)) return false;
    if (const auto at = r.find("position"); at != r.end()) {
        if (!at->is_array() || at->size() != 2) return false;
        rule.position = pointOf((*at)[0], (*at)[1]);
        if (!rule.position) return false;
    }
    for (const auto &[key, id] : {std::pair{"timeline", &rule.timeline}, std::pair{"other", &rule.other},
                                  std::pair{"onlyWhile", &rule.onlyWhile}, std::pair{"completed", &rule.completed}}) {
        *id = idOf(r, key);
        if (text(r, key) != idText(*id) || (*id && !d.timelines.count(*id))) return false;
    }
    rule.source = addressOf(member(r, "source"));
    rule.target = addressOf(member(r, "target"));
    if (rule.completed ? !rule.timeline : !complete(rule.source)) return false;
    if (!rule.timeline && !complete(rule.target)) return false;
    rule.name = text(r, "name");
    rule.scene = text(r, "scene");
    rule.threshold = number(r, "threshold", rule.threshold);
    rule.cooldown = std::clamp<Time>(integer(r, "debounce", 300), 0, Document::kMaxCooldown);
    return true;
}

bool readPreset(const Json &p, const Document &d, Document::Preset &preset)
{
    const Json &entries = member(p, "entries");
    preset.id = idOf(p, "id");
    if (!enumOf(p, "scope", 3, preset.scope) || !entries.is_array() || !preset.id || preset.id >= d.nextPreset) return false;
    preset.name = text(p, "name");
    preset.timing = tree::Preset::fromJson(jsonbound::dump(objectOf(member(p, "timing"))));
    for (const Json &entry : entries) {
        const Json &e = objectOf(entry);
        const Json &value = member(e, "value");
        auto target = addressOf(member(e, "target"));
        if (!complete(target) || !value.is_number()) return false;
        preset.entries.push_back({std::move(target), value.get<double>()});
    }
    return true;
}

bool readVariable(const Json &v, const Document &d, Document::Variable &variable)
{
    variable.id = idOf(v, "id");
    variable.name = text(v, "name");
    variable.source = addressOf(member(v, "source"));
    variable.mapping = boolean(v, "mapping", false);
    variable.clamp = boolean(v, "clamp", false);
    variable.inputLow = number(v, "inputLow", 0);
    variable.inputHigh = number(v, "inputHigh", 0);
    variable.outputLow = number(v, "outputLow", 0);
    variable.outputHigh = number(v, "outputHigh", 0);
    variable.smoothing = integer(v, "smoothing", -1);
    return variable.id && variable.id < kTimelineHolder - 1 && !d.timelines.count(variable.id) && !variable.name.empty()
        && variable.source.device < kTimelineHolder && variable.valid();
}

// A preset that is missing must never become another one, given the same id later
bool presetsReserved(const Document &d)
{
    const auto reserved = [&](const sequence::Step &step) { return step.snapshot < d.nextPreset && step.preset < d.nextPreset; };
    for (const auto &list : d.sequences.sequences)
        for (const auto &step : list.steps) {
            if (!reserved(step) || !std::all_of(step.actions.begin(), step.actions.end(), reserved)) return false;
            const auto &release = step.control.release;
            if (release.mode == sequence::CueRelease::Mode::Preset && release.snapshot >= d.nextPreset) return false;
        }
    return true;
}

bool readSession(const Json &session, Document &d)
{
    for (const auto *key : {"samples", "baseline", "initialValues"})
        if (!member(session, key).is_array()) return false;
    for (const Json &row : member(session, "samples")) {
        if (!row.is_array() || row.size() != 4 || !row[0].is_number() || !row[2].is_string() || !row[3].is_number()) return false;
        const double offset = row[0].get<double>();
        if (offset < 0 || offset > double(kVariableHolder) || offset != std::floor(offset)) return false;
        if (!d.session.append({Time(offset), {idOf(row[1]), row[2].get<std::string>()}, row[3].get<double>()})) return false;
    }
    for (const Json &row : member(session, "baseline"))
        if (!row.is_array() || row.size() != 2 || !d.timelines.count(idOf(row[0])) || !row[1].is_number()
            || !d.sessionTimelines.emplace(idOf(row[0]), row[1].get<double>()).second)
            return false;
    for (const Json &row : member(session, "initialValues")) {
        if (!row.is_array() || row.size() != 3 || !row[1].is_string() || !row[2].is_number()) return false;
        const Address at{idOf(row[0]), row[1].get<std::string>()};
        if (!complete(at) || !d.sessionValues.emplace(std::pair{at.device, at.path}, row[2].get<double>()).second) return false;
    }
    return true;
}

} // namespace

std::string toJson(const Document &d)
{
    Json timelines = Json::array(), rules = Json::array(), variables = Json::array(), presets = Json::array(), positions = Json::array();
    Json samples = Json::array(), baseline = Json::array(), values = Json::array();
    for (const auto &entry : d.timelines) timelines.push_back(Json::parse(animation::toJson(entry.second)));
    for (const auto &r : d.rules) {
        Json rule{{"name", r.name}, {"source", addressJson(r.source)}, {"target", addressJson(r.target)}, {"timeline", idText(r.timeline)},
                  {"other", idText(r.other)}, {"threshold", r.threshold}, {"debounce", r.cooldown}, {"mode", int(r.mode)},
                  {"retrigger", int(r.retrigger)}, {"onlyWhile", idText(r.onlyWhile)}, {"edge", int(r.edge)}, {"completed", idText(r.completed)}};
        if (!r.scene.empty()) rule["scene"] = r.scene;
        if (r.position) rule["position"] = Json::array({r.position->x, r.position->y});
        rules.push_back(std::move(rule));
    }
    for (const auto &v : d.variables)
        variables.push_back({{"id", idText(v.id)}, {"name", v.name}, {"source", addressJson(v.source)}, {"mapping", v.mapping},
                             {"clamp", v.clamp}, {"inputLow", v.inputLow}, {"inputHigh", v.inputHigh}, {"outputLow", v.outputLow},
                             {"outputHigh", v.outputHigh}, {"smoothing", v.smoothing}});
    for (const auto &p : d.presets) {
        Json entries = Json::array();
        for (const auto &entry : p.entries) entries.push_back({{"target", addressJson(entry.target)}, {"value", entry.value}});
        auto timing = p.timing;
        timing.values.clear();
        presets.push_back({{"id", idText(p.id)}, {"name", p.name}, {"scope", int(p.scope)}, {"entries", std::move(entries)},
                           {"timing", Json::parse(timing.toJson())}});
    }
    for (const auto &[id, at] : d.positions) positions.push_back(Json::array({idText(id), at.x, at.y}));
    for (const auto &s : d.session.samples())
        samples.push_back(Json::array({s.offset, idText(s.source.device), s.source.path, s.value}));
    for (const auto &[id, time] : d.sessionTimelines) baseline.push_back(Json::array({idText(id), time}));
    for (const auto &[key, value] : d.sessionValues) values.push_back(Json::array({idText(key.first), key.second, value}));
    return jsonbound::dump({{"version", Document::kVersion}, {"timelines", std::move(timelines)},
                            {"sequences", Json::parse(sequence::toJson(d.sequences))}, {"triggers", std::move(rules)},
                            {"variables", std::move(variables)}, {"presets", std::move(presets)}, {"current", idText(d.current)},
                            {"nextId", idText(d.nextId)}, {"nextPresetId", idText(d.nextPreset)}, {"positions", std::move(positions)},
                            {"session", {{"samples", std::move(samples)}, {"baseline", std::move(baseline)}, {"initialValues", std::move(values)}}}});
}

std::optional<Document> documentFromJson(std::string_view json)
{
    const Json root = jsonbound::parseBounded(json);
    if (!root.is_object() || integer(root, "version", -1) != Document::kVersion || !member(root, "sequences").is_object()) return {};
    for (const auto *key : {"timelines", "triggers", "presets", "variables", "positions"})
        if (!member(root, key).is_array()) return {};
    Document d;
    auto sequences = sequence::documentFromJson(jsonbound::dump(member(root, "sequences")));
    if (!sequences) return {};
    d.sequences = std::move(*sequences);
    d.nextId = std::max<Id>(idOf(root, "nextId"), 1);
    d.nextPreset = idOf(root, "nextPresetId");
    if (!d.nextPreset) return {};

    for (const Json &entry : member(root, "timelines")) {
        auto timeline = animation::animationFromJson(jsonbound::dump(entry));
        if (!timeline || !timeline->id || timeline->id >= kTimelineHolder - 1) return {};
        const Id id = timeline->id;
        d.nextId = std::max(d.nextId, id + 1);
        if (!d.timelines.emplace(id, std::move(*timeline)).second) return {};
    }
    for (const Json &entry : member(root, "triggers"))
        if (!readRule(objectOf(entry), d, d.rules.emplace_back())) return {};
    if (hasFeedback(std::vector<Rule>(d.rules.begin(), d.rules.end()))) return {};
    std::set<Id> ids;
    for (const Json &entry : member(root, "presets"))
        if (auto &preset = d.presets.emplace_back(); !readPreset(objectOf(entry), d, preset) || !ids.insert(preset.id).second) return {};
    if (!presetsReserved(d)) return {};
    ids.clear();
    for (const Json &entry : member(root, "variables")) {
        auto &variable = d.variables.emplace_back();
        if (!readVariable(objectOf(entry), d, variable) || !ids.insert(variable.id).second) return {};
        d.nextId = std::max(d.nextId, variable.id + 1);
    }
    if (d.nextId >= kTimelineHolder - 1) return {};
    if (!readSession(objectOf(member(root, "session")), d)) return {};
    for (const Json &row : member(root, "positions")) {
        if (!row.is_array() || row.size() != 3 || !d.timelines.count(idOf(row[0]))) return {};
        const auto at = pointOf(row[1], row[2]);
        if (!at || !d.positions.emplace(idOf(row[0]), *at).second) return {};
    }
    d.current = idOf(root, "current");
    if (!d.timelines.count(d.current)) d.current = d.timelines.empty() ? 0 : d.timelines.begin()->first;
    return d;
}

std::vector<Issue> review(const Document &document)
{
    std::vector<Issue> issues;
    std::set<std::string> scenes;
    const auto hasPreset = [&](Id id) {
        return std::any_of(document.presets.begin(), document.presets.end(), [id](const auto &p) { return p.id == id; });
    };
    const auto hasVariable = [&](Id id) {
        return std::any_of(document.variables.begin(), document.variables.end(), [id](const auto &v) { return v.id == id; });
    };
    for (const auto &list : document.sequences.sequences) {
        std::size_t cue = 0;
        for (const auto &step : list.steps) {
            ++cue;
            const auto say = [&](Issue::Kind kind, Id id = 0, std::string text = {}) { issues.push_back({kind, list.name, cue, id, std::move(text)}); };
            if (!step.scene.empty()) scenes.insert(step.scene);
            const auto variable = [&](Id id) {
                if (id && !hasVariable(id)) say(Issue::Kind::MissingVariable, id);
            };
            for (const Id id : step.control.holds) variable(id);
            variable(step.control.weight);
            if (step.control.release.mode == sequence::CueRelease::Mode::Preset && !hasPreset(step.control.release.snapshot))
                say(Issue::Kind::MissingReleasePreset, step.control.release.snapshot);
            std::set<std::pair<Id, std::string>> writes;
            bool plays = false;
            const auto action = [&](const sequence::Step &a) {
                if (a.timeline) {
                    const auto played = document.timelines.find(a.timeline);
                    if (played == document.timelines.end()) return say(Issue::Kind::MissingTimeline, a.timeline);
                    if (a.action != timeline::Action::Play) return;
                    plays = true;
                    for (const auto &track : played->second.tracks)
                        if (track.holder && !writes.emplace(track.holder, track.path).second) say(Issue::Kind::SharedTarget, a.timeline, track.path);
                } else if (a.preset) {
                    if (!hasPreset(a.preset)) say(Issue::Kind::MissingPreset, a.preset);
                } else if (!a.sequence) {
                    say(Issue::Kind::NoAction);
                }
            };
            if (step.actions.empty()) action(step);
            else std::for_each(step.actions.begin(), step.actions.end(), action);
            if (!plays && step.control.weight) say(Issue::Kind::WeightWithoutPlay);
        }
    }
    for (const auto &rule : document.rules) {
        if (!rule.scene.empty() && !scenes.count(rule.scene)) issues.push_back({Issue::Kind::UnusedScene, rule.name, 0, 0, rule.scene});
        for (const Id id : {rule.timeline, rule.other, rule.onlyWhile, rule.completed})
            if (id && !document.timelines.count(id)) issues.push_back({Issue::Kind::MissingTimeline, rule.name, 0, id, {}});
    }
    return issues;
}

} // namespace pxs::core::scenario
