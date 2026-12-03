// The interactions' JSON: the format of NyxMap's projects (Interaction::toJson / fromJson of pxs-qt), read with the same leniency (a value
// that is not of its type gives the default, every clamp kept) and bounded (kMax… of interaction.h).
#include "interaction_json.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace pxs::core::interaction {
namespace json {
namespace {

// ---- reading as Qt's QJsonValue does: what is not of the type asked gives the default

std::string text(const Json &o, const char *k)
{
    const auto it = o.find(k);
    return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
}

bool boolean(const Json &o, const char *k, bool def)
{
    const auto it = o.find(k);
    return it != o.end() && it->is_boolean() ? it->get<bool>() : def;
}

double number(const Json &o, const char *k, double def)
{
    const auto it = o.find(k);
    return it != o.end() && it->is_number() ? it->get<double>() : def;
}

// A whole number within int's range; else the default (QJsonValue::toInt)
int integer(const Json &v, int def)
{
    if (!v.is_number()) return def;
    const double d = v.get<double>();
    if (!std::isfinite(d) || d != std::floor(d) || d < double(std::numeric_limits<int>::min()) || d > double(std::numeric_limits<int>::max()))
        return def;
    return int(d);
}
int integer(const Json &o, const char *k, int def)
{
    const auto it = o.find(k);
    return it == o.end() ? def : integer(*it, def);
}

// An id in a file: a string of digits (QString::toULongLong: spaces around allowed, 0 when it is not one)
std::uint64_t id(const Json &o, const char *k)
{
    const std::string s = text(o, k);
    std::size_t b = 0, e = s.size();
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; };
    while (b < e && space(s[b])) ++b;
    while (e > b && space(s[e - 1])) --e;
    if (b < e && s[b] == '+') ++b;
    if (b == e) return 0;
    std::uint64_t value = 0;
    for (std::size_t i = b; i < e; ++i) {
        if (s[i] < '0' || s[i] > '9') return 0;
        const auto digit = std::uint64_t(s[i] - '0');
        if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10) return 0;
        value = value * 10 + digit;
    }
    return value;
}

const Json &member(const Json &o, const char *k)
{
    static const Json null;
    const auto it = o.find(k);
    return it == o.end() ? null : *it;
}

const Json &arrayOf(const Json &o, const char *k)
{
    static const Json empty = Json::array();
    const Json &v = member(o, k);
    return v.is_array() ? v : empty;
}

const Json &objectOf(const Json &v)
{
    static const Json empty = Json::object();
    return v.is_object() ? v : empty;
}

bool fits(const std::string &s) { return s.size() <= kMaxText; }

std::string trimmed(const std::string &s)
{
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; };
    std::size_t b = 0, e = s.size();
    while (b < e && space(s[b])) ++b;
    while (e > b && space(s[e - 1])) --e;
    return s.substr(b, e - b);
}

template <typename E, std::size_t N> E keyed(const char *const (&keys)[N], const std::string &k, E def)
{
    for (std::size_t i = 0; i < N; ++i)
        if (k == keys[i]) return E(int(i));
    return def;
}
const char *const kSources[] = {"keyboard", "midi", "osc", "internal", "audio", "device"};
const char *const kMidi[] = {"cc", "note", "pitch_bend", "program"};
const char *const kOps[] = {"eq", "ne", "gt", "ge", "lt", "le", "in", "out"};

Json curveJson(const std::vector<timeline::Key> &curve)
{
    Json keys = Json::array();
    for (const timeline::Key &k : curve) {
        Json kj{{"t", k.t}, {"v", k.v}, {"curve", k.curve}};
        if (k.hasIn()) kj["in"] = Json::array({k.inDt, k.inDv});
        if (k.hasOut()) kj["out"] = Json::array({k.outDt, k.outDv});
        keys.push_back(std::move(kj));
    }
    return keys;
}

bool readCurve(const Json &a, std::vector<timeline::Key> *out)
{
    if (a.size() > kMaxCurveKeys) return false;
    std::vector<timeline::Key> curve;
    for (const Json &v : a) {
        const Json &kj = objectOf(v);
        timeline::Key k;
        k.t = std::clamp(number(kj, "t", 0), 0.0, 1.0);
        k.v = number(kj, "v", 0);
        k.curve = integer(kj, "curve", 0);
        const Json &in = arrayOf(kj, "in"), &o = arrayOf(kj, "out");
        const auto at = [](const Json &array, std::size_t i) { return i < array.size() && array[i].is_number() ? array[i].get<double>() : 0.0; };
        k.inDt = at(in, 0);
        k.inDv = at(in, 1);
        k.outDt = at(o, 0);
        k.outDv = at(o, 1);
        curve.push_back(k);
    }
    std::sort(curve.begin(), curve.end(), [](const timeline::Key &x, const timeline::Key &y) { return x.t < y.t; });
    if (curve.empty()) curve = filter::straightCurve();
    *out = std::move(curve);
    return true;
}

Json filtersJson(const std::vector<Stage> &filters)
{
    Json a = Json::array();
    for (const Stage &s : filters) a.push_back(write(s));
    return a;
}

// A chain's filters: the objects of the array (anything else skipped)
bool readFilters(const Json &a, std::vector<Stage> *out)
{
    if (a.size() > kMaxStages) return false;
    std::vector<Stage> filters;
    for (const Json &v : a) {
        if (!v.is_object()) continue;
        Stage s;
        if (!read(v, &s)) return false;
        filters.push_back(std::move(s));
    }
    *out = std::move(filters);
    return true;
}

Json consequencesJson(const std::vector<Consequence> &list)
{
    Json a = Json::array();
    for (const Consequence &c : list) {
        if (c.sendsOsc()) {
            std::optional<Json> parsed = c.oscArguments.empty() ? std::nullopt : parse(c.oscArguments);
            Json arguments = parsed && parsed->is_array() ? std::move(*parsed) : Json::array();
            a.push_back(Json{{"osc_destination", c.oscDestination}, {"osc_address", c.oscAddress}, {"osc_arguments", std::move(arguments)}});
        } else {
            a.push_back(Json{{"layer", std::to_string(c.holder)}, {"param", c.path}, {"value", c.value}, {"time", c.time}, {"curve", c.curve}});
        }
    }
    return a;
}

bool readConsequences(const Json &a, std::vector<Consequence> *out)
{
    if (a.size() > kMaxConsequences) return false;
    std::vector<Consequence> list;
    for (const Json &x : a) {
        const Json &c = objectOf(x);
        Consequence q;
        q.holder = id(c, "layer");
        q.path = text(c, "param");
        const double value = number(c, "value", 1);
        q.value = std::isfinite(value) ? value : 1;
        const double time = number(c, "time", 0);
        q.time = std::isfinite(time) ? std::clamp(time, 0.0, 600.0) : 0;
        q.curve = std::clamp(integer(c, "curve", 3), 0, 5);
        q.oscDestination = text(c, "osc_destination");
        q.oscAddress = text(c, "osc_address");
        const Json &arguments = arrayOf(c, "osc_arguments");
        if (arguments.size() > kMaxOscArguments) return false;
        q.oscArguments = arguments.empty() ? std::string() : dump(arguments);
        if (!fits(q.path) || !fits(q.oscDestination) || !fits(q.oscAddress)) return false;
        if (q.sendsOsc() || !q.path.empty()) list.push_back(std::move(q));
    }
    *out = std::move(list);
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------
std::optional<Json> parse(std::string_view text)
{
    if (text.size() > kMaxDocumentBytes) return std::nullopt;
    Json v = Json::parse(text.begin(), text.end(), nullptr, false);
    if (v.is_discarded()) return std::nullopt;
    // Its nesting, walked with a stack of its own: a value deeper than kMaxDepth is refused before anything copies or writes it
    std::vector<std::pair<const Json *, std::size_t>> stack{{&v, 1}};
    while (!stack.empty()) {
        const auto [node, depth] = stack.back();
        stack.pop_back();
        if (!node->is_structured()) continue;
        if (depth > kMaxDepth) return std::nullopt;
        for (const Json &child : *node)
            if (child.is_structured()) stack.emplace_back(&child, depth + 1);
    }
    return std::optional<Json>(std::move(v));
}

std::string dump(const Json &v) { return v.dump(-1, ' ', false, Json::error_handler_t::replace); }

// ---------------------------------------------------------------------------
// A stage
// ---------------------------------------------------------------------------
Json write(const Stage &s)
{
    Json o{{"type", filter::key(s.kind)}};
    if (!s.name.empty()) o["name"] = s.name;
    if (!s.enabled) o["enabled"] = false;
    for (int w = 0; w < filter::kSettingCount; ++w)
        if (filter::setting(s.kind, w).name) o[std::string(1, char('a' + w))] = s.value(w);
    if (s.kind == filter::Kind::Math) o["op"] = filter::key(s.op);
    if (s.kind == filter::Kind::Curve) o["curve"] = curveJson(s.curve);
    if (s.kind == filter::Kind::Envelope && !s.adsrControl.empty()) o["adsr_control"] = s.adsrControl;
    return o;
}

bool read(const Json &o, Stage *out)
{
    Stage s = Stage::made(filter::kindFromKey(text(o, "type")).value_or(filter::Kind::Average));
    s.name = trimmed(text(o, "name"));
    s.enabled = boolean(o, "enabled", true);
    for (int w = 0; w < filter::kSettingCount; ++w) {
        const double v = number(o, std::string(1, char('a' + w)).c_str(), s.value(w));
        if (std::isfinite(v)) s.value(w) = v;
    }
    s.op = filter::mathOpFromKey(text(o, "op")).value_or(filter::MathOp::Multiply);
    if (s.kind == filter::Kind::Curve && !readCurve(arrayOf(o, "curve"), &s.curve)) return false;
    if (s.kind == filter::Kind::Envelope) s.adsrControl = text(o, "adsr_control");
    if (!fits(s.name) || !fits(s.adsrControl)) return false;
    *out = std::move(s);
    return true;
}

// ---------------------------------------------------------------------------
// An interaction
// ---------------------------------------------------------------------------
Json write(const Interaction &it)
{
    Json o = Json::object();
    o["id"] = std::to_string(it.id); // ids are strings in files
    if (!it.name.empty()) o["name"] = it.name;
    if (it.group) o["group"] = std::to_string(it.group);
    o["enabled"] = it.enabled;
    o["source"] = key(it.source);
    switch (it.source) {
    case Source::Keyboard: o["key"] = it.key; break;
    case Source::Midi:
        if (!it.midiPort.empty()) o["port"] = it.midiPort;
        o["channel"] = it.midiChannel;
        o["message"] = key(it.midiMessage);
        o["number"] = it.midiNumber;
        break;
    case Source::Osc:
        o["address"] = it.oscAddress;
        o["argument"] = it.oscArgument;
        break;
    case Source::Internal:
        o["source_layer"] = std::to_string(it.sourceHolder);
        o["source_param"] = it.sourcePath;
        break;
    case Source::Device:
        o["source_device"] = std::to_string(it.sourceHolder);
        o["source_param"] = it.sourcePath;
        break;
    case Source::Audio:
        o["audio_low"] = it.audioLow;
        o["audio_high"] = it.audioHigh;
        o["audio_feature"] = int(it.audioFeature);
        o["audio_input"] = it.audioInput;
        if (it.audioFeature == AudioFeature::Hit) {
            o["audio_sensitivity"] = it.audioSensitivity;
            o["audio_gap"] = it.audioGap;
        }
        break;
    }
    o["layer"] = std::to_string(it.holder);
    o["param"] = it.path;
    o["color_map_alpha"] = it.colorMapAlpha;
    if (!it.xyInputs.empty()) {
        Interaction y = it.xyInputs.front();
        y.xyInputs.clear();
        o["xy_y"] = write(y);
    }
    o["master"] = it.master;
    o["filters"] = filtersJson(it.filters);
    if (!it.sharedFilters.empty()) o["shared_filters"] = filtersJson(it.sharedFilters);
    o["takeover"] = it.takeover == Takeover::PickUp ? "pickup" : "jump";
    if (it.isAction()) {
        o["mode"] = "action";
        Json conditions = Json::array();
        for (const Condition &c : it.conditions)
            conditions.push_back(Json{{"op", key(c.op)}, {"a", c.a}, {"b", c.b}});
        o["conditions"] = std::move(conditions);
        o["conditions_all"] = it.conditionsAll;
        o["if_true"] = consequencesJson(it.onTrue);
        o["if_false"] = consequencesJson(it.onFalse);
    }
    return o;
}

bool read(const Json &object, Interaction *out, int depth)
{
    if (depth > 1) return false;
    const Json &o = objectOf(object);
    Interaction it;
    it.id = id(o, "id");
    it.name = text(o, "name");
    it.group = id(o, "group");
    it.enabled = boolean(o, "enabled", true);
    it.source = keyed(kSources, text(o, "source"), Source::Keyboard);
    it.key = text(o, "key");
    it.midiPort = text(o, "port");
    it.midiChannel = std::clamp(integer(o, "channel", 0), 0, 16);
    it.midiMessage = keyed(kMidi, text(o, "message"), MidiKind::ControlChange);
    it.midiNumber = std::clamp(integer(o, "number", 0), 0, 127);
    it.oscAddress = text(o, "address");
    it.oscArgument = std::max(0, integer(o, "argument", 0));
    it.sourceHolder = id(o, it.source == Source::Device ? "source_device" : "source_layer");
    it.sourcePath = text(o, "source_param");
    const auto bounded = [](double v, double fallback) { return std::isfinite(v) ? std::clamp(v, 20., 20000.) : fallback; };
    it.audioLow = bounded(number(o, "audio_low", 20), 20);
    it.audioHigh = bounded(number(o, "audio_high", 20000), 20000);
    if (it.audioLow > it.audioHigh) std::swap(it.audioLow, it.audioHigh);
    it.audioFeature = AudioFeature(std::clamp(integer(o, "audio_feature", 0), 0, 3));
    {
        const double s = number(o, "audio_sensitivity", 0.5), g = number(o, "audio_gap", 0.08);
        it.audioSensitivity = std::isfinite(s) ? std::clamp(s, 0., 1.) : 0.5;
        it.audioGap = std::isfinite(g) ? std::clamp(g, 0.04, 2.) : 0.08;
    }
    it.audioInput = boolean(o, "audio_input", false);
    it.holder = id(o, "layer");
    it.path = text(o, "param");
    it.colorMapAlpha = boolean(o, "color_map_alpha", false);
    if (const Json &y = member(o, "xy_y"); y.is_object()) {
        Json child = y;
        child.erase("xy_y"); // fixed arity: never nested interactions
        Interaction second;
        if (!read(child, &second, depth + 1)) return false;
        it.xyInputs.push_back(std::move(second));
    }
    it.master = std::clamp(number(o, "master", 1), 0.0, 1.0);
    if (!readFilters(arrayOf(o, "filters"), &it.filters)) return false;
    if (!readFilters(arrayOf(o, "shared_filters"), &it.sharedFilters)) return false;
    it.takeover = text(o, "takeover") == "pickup" ? Takeover::PickUp : Takeover::Jump;
    // An XY mapping drives its point: never an Action
    it.mode = text(o, "mode") == "action" && it.xyInputs.empty() ? Mode::Action : Mode::Mapping;
    const Json &conditions = arrayOf(o, "conditions");
    if (conditions.size() > kMaxConditions) return false;
    for (const Json &v : conditions) {
        const Json &c = objectOf(v);
        Condition cond;
        cond.op = keyed(kOps, text(c, "op"), ConditionOp::GreaterOrEqual);
        const double a = number(c, "a", 0.5), b = number(c, "b", 1);
        cond.a = std::isfinite(a) ? a : 0.5;
        cond.b = std::isfinite(b) ? b : 1;
        it.conditions.push_back(cond);
    }
    it.conditionsAll = boolean(o, "conditions_all", true);
    if (!readConsequences(arrayOf(o, "if_true"), &it.onTrue) || !readConsequences(arrayOf(o, "if_false"), &it.onFalse)) return false;
    for (const std::string *s : {&it.name, &it.key, &it.midiPort, &it.oscAddress, &it.sourcePath, &it.path})
        if (!fits(*s)) return false;
    *out = std::move(it);
    return true;
}

// ---------------------------------------------------------------------------
// A group, a graph
// ---------------------------------------------------------------------------
Json write(const Group &g)
{
    Json o{{"id", std::to_string(g.id)}, {"name", g.name}};
    if (g.parent) o["parent"] = std::to_string(g.parent);
    return o;
}

bool read(const Json &object, Group *out)
{
    const Json &o = objectOf(object);
    Group g;
    g.id = id(o, "id");
    g.name = text(o, "name");
    g.parent = id(o, "parent");
    if (!fits(g.name)) return false;
    *out = std::move(g);
    return true;
}

Json write(const Graph &g)
{
    Json nodes = Json::array(), edges = Json::array();
    for (const Graph::Node &node : g.nodes)
        nodes.push_back(Json{{"id", std::to_string(node.id)}, {"kind", int(node.kind)}, {"settings", write(node.settings)},
                             {"mix", node.mix}, {"selected_input", node.selectedInput}, {"x", node.x}, {"y", node.y},
                             {"positioned", node.positioned}, {"mapping", std::to_string(node.mapping)}});
    for (const Graph::Edge &edge : g.edges)
        edges.push_back(Json{{"from", std::to_string(edge.from)}, {"to", std::to_string(edge.to)}, {"port", edge.port}});
    return Json{{"version", 1}, {"nodes", std::move(nodes)}, {"edges", std::move(edges)}};
}

bool read(const Json &object, Graph *out, std::string *error)
{
    const auto fail = [&](const char *why) {
        if (error) *error = why;
        return false;
    };
    const Json &o = objectOf(object);
    if (integer(o, "version", -1) != 1 || !member(o, "nodes").is_array() || !member(o, "edges").is_array())
        return fail("Invalid graph document");
    const Json &nodes = member(o, "nodes"), &edges = member(o, "edges");
    if (nodes.size() > kMaxGraphNodes || edges.size() > kMaxGraphEdges) return fail("Graph too large");
    Graph candidate;
    for (const Json &value : nodes) {
        const Json &n = objectOf(value);
        Graph::Node node;
        node.id = id(n, "id");
        node.kind = Graph::Kind(integer(n, "kind", -1));
        if (!read(member(n, "settings"), &node.settings)) return fail("Graph node past a limit");
        node.mix = number(n, "mix", .5);
        node.selectedInput = integer(n, "selected_input", 0);
        node.x = number(n, "x", 0);
        node.y = number(n, "y", 0);
        node.positioned = boolean(n, "positioned", false);
        node.mapping = id(n, "mapping");
        candidate.nodes.push_back(std::move(node));
    }
    for (const Json &value : edges) {
        const Json &e = objectOf(value);
        candidate.edges.push_back({id(e, "from"), id(e, "to"), integer(e, "port", 0)});
    }
    if (!candidate.compile(nullptr, error)) return false;
    *out = std::move(candidate);
    return true;
}

} // namespace json

// ---------------------------------------------------------------------------
// The public face: text in, text out
// ---------------------------------------------------------------------------
std::string toJson(const Interaction &it) { return json::dump(json::write(it)); }
std::string toJson(const Stage &s) { return json::dump(json::write(s)); }
std::string toJson(const Graph &graph) { return json::dump(json::write(graph)); }

std::optional<Interaction> interactionFromJson(std::string_view text)
{
    const auto v = json::parse(text);
    Interaction it;
    if (!v || !v->is_object() || !json::read(*v, &it)) return std::nullopt;
    return it;
}

std::optional<Stage> stageFromJson(std::string_view text)
{
    const auto v = json::parse(text);
    Stage s;
    if (!v || !v->is_object() || !json::read(*v, &s)) return std::nullopt;
    return s;
}

std::optional<Graph> graphFromJson(std::string_view text, std::string *error)
{
    const auto v = json::parse(text);
    if (!v) {
        if (error) *error = "Not JSON";
        return std::nullopt;
    }
    Graph g;
    if (!json::read(*v, &g, error)) return std::nullopt;
    return g;
}

} // namespace pxs::core::interaction
