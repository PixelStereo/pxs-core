// The interactions run (pxs/core/interaction/runner.h): their list, their sources' events, and the chains run each frame. From NyxMap's
// engine, where it was written first; the application's own parts are behind Host.
#include <pxs/core/interaction/runner.h>

#include "interaction_json.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace pxs::core::interaction {
namespace {

// Each one has a name of its own (its address in OSC, its name in the presets and the snapshots): an empty one is given "Interaction N",
// one taken gets a number after it
void nameInteractions(std::vector<Interaction> &list)
{
    std::set<std::string> taken;
    int next = 1;
    const auto trimmed = [](const std::string &s) {
        const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; };
        std::size_t b = 0, e = s.size();
        while (b < e && space(s[b])) ++b;
        while (e > b && space(s[e - 1])) --e;
        return s.substr(b, e - b);
    };
    for (Interaction &it : list) {
        std::string base = trimmed(it.name);
        if (base.empty()) {
            while (taken.count("Interaction " + std::to_string(next))) ++next;
            base = "Interaction " + std::to_string(next);
        }
        std::string n = base;
        for (int k = 2; taken.count(n); ++k) n = base + " " + std::to_string(k);
        it.name = n;
        taken.insert(n);
    }
}

bool sameInputBinding(const Interaction &a, const Interaction &b)
{
    return a.source == b.source && a.key == b.key && a.midiPort == b.midiPort && a.midiChannel == b.midiChannel &&
           a.midiMessage == b.midiMessage && a.midiNumber == b.midiNumber && a.oscAddress == b.oscAddress &&
           a.oscArgument == b.oscArgument && a.sourceHolder == b.sourceHolder && a.sourcePath == b.sourcePath &&
           a.audioLow == b.audioLow && a.audioHigh == b.audioHigh && a.audioFeature == b.audioFeature &&
           a.audioInput == b.audioInput && a.holder == b.holder && a.path == b.path;
}

bool sameXyInput(const Interaction &a, const Interaction &b)
{
    if (a.xyInputs.empty() != b.xyInputs.empty()) return false;
    return a.xyInputs.empty() || sameInputBinding(a.xyInputs.front(), b.xyInputs.front());
}

double tolerance(const Info &info) { return std::max(info.step, 0.01 * std::abs(info.max - info.min)); }

bool startsWith(const std::string &s, const char *prefix)
{
    const std::string_view p(prefix);
    return s.size() >= p.size() && std::string_view(s).substr(0, p.size()) == p;
}

bool endsWith(const std::string &s, const char *suffix)
{
    const std::string_view x(suffix);
    return s.size() >= x.size() && std::string_view(s).substr(s.size() - x.size()) == x;
}

const char kRgba[] = "rgba";
std::string channelPath(const std::string &path, std::size_t c) { return path + '/' + kRgba[c]; }

} // namespace

// ---------------------------------------------------------------------------
// The host's defaults
// ---------------------------------------------------------------------------
Host::~Host() = default;
bool Host::writable(std::uint64_t) const { return true; }
void Host::written(std::uint64_t, const std::string &) {}
bool Host::writeOutput(const std::string &, double, bool) { return false; }
bool Host::rewritesEachFrame(const std::string &) const { return false; }
void Host::sendOsc(const Consequence &, double) {}
double Host::audioBand(bool, double, double) { return 0; }
double Host::audioLevel(bool) { return 0; }
double Host::audioOnset(bool) { return 0; }
OnsetFlux Host::audioFlux(bool) { return {}; }
bool Host::adsr(const std::string &, std::array<double, 4> *) const { return false; }
void Host::fired(std::uint64_t, bool) {}

bool Host::setEventValue(std::uint64_t holder, const std::string &path, double v)
{
    if (holder && !writable(holder)) return false;
    Info declared;
    if (!info(holder, path, &declared)) return false;
    if (!(declared.access & Info::Write) || declared.type == Info::Type::Text) return false;
    Value value; // an action: none
    if (declared.type == Info::Type::Bool) value = Value(v >= 0.5);
    else if (declared.type == Info::Type::Choice) {
        if (!declared.choices.empty())
            value = Value(declared.choices[std::size_t(std::clamp(int(std::lround(v)), 0, int(declared.choices.size()) - 1))]);
        else value = Value(std::string());
    } else if (declared.isNumber()) value = Value(v);
    const bool wrote = write(holder, path, value);
    if (wrote && holder) written(holder, path); // a fade running on it lets go
    return wrote;
}

void Host::runConsequence(const Consequence &c, double sourceValue)
{
    if (c.sendsOsc()) {
        sendOsc(c, sourceValue);
        return;
    }
    const bool osc = startsWith(c.path, "output/osc/");
    if (!c.holder && writeOutput(c.path, osc ? sourceValue : c.value, true)) return;
    written(c.holder, c.path);
    setEventValue(c.holder, c.path, c.value);
}

// One frame's audio, read once and only when asked. A show commonly maps the same few audio regions to several targets: each exact region
// is measured once per frame, fixed storage avoiding heap work
struct Runner::Audio {
    Host &host;
    struct Band {
        bool input;
        float low, high, value;
    };
    std::array<Band, 32> bands{};
    std::size_t bandCount = 0;
    std::array<std::optional<double>, 2> level{}, onset{};
    std::array<std::optional<OnsetFlux>, 2> flux{};

    double band(bool input, float low, float high)
    {
        for (std::size_t i = 0; i < bandCount; ++i)
            if (bands[i].input == input && bands[i].low == low && bands[i].high == high) return double(bands[i].value);
        const float value = float(host.audioBand(input, double(low), double(high)));
        if (bandCount < bands.size()) bands[bandCount++] = {input, low, high, value};
        return double(value);
    }
    const OnsetFlux &fluxOf(bool input)
    {
        auto &f = flux[input ? 1 : 0];
        if (!f) f = host.audioFlux(input);
        return *f;
    }
    // Band, Level, Onset (a Hit is the detector's: hit())
    double value(const Interaction &it)
    {
        const std::size_t k = it.audioInput ? 1 : 0;
        switch (it.audioFeature) {
        case AudioFeature::Band: return band(it.audioInput, float(it.audioLow), float(it.audioHigh));
        case AudioFeature::Level:
            if (!level[k]) level[k] = host.audioLevel(it.audioInput);
            return *level[k];
        case AudioFeature::Hit:
        case AudioFeature::Onset: break;
        }
        if (!onset[k]) onset[k] = host.audioOnset(it.audioInput);
        return *onset[k];
    }
    double value(const Interaction &it, Processor &proc, double dt)
    {
        return it.audioFeature == AudioFeature::Hit ? proc.hit(fluxOf(it.audioInput), it, dt) : value(it);
    }
};

// ---------------------------------------------------------------------------
// The list
// ---------------------------------------------------------------------------
void Runner::configureTarget(Interaction &it, std::uint64_t holder, const std::string &path) const
{
    if (it.holder == holder && it.path == path && !it.xyInputs.empty()) return;
    it.holder = holder;
    it.path = path;
    it.xyInputs.clear();
    Info x, y;
    if (m_host.info(holder, path + "/x", &x) && x.pointComponent == 0 && m_host.info(holder, path + "/y", &y) && y.pointComponent == 1) {
        Interaction second = it;
        second.id = 0;
        second.name.clear();
        second.holder = 0;
        second.path.clear();
        if (second.source == Source::Osc) second.oscArgument = std::min(63, second.oscArgument + 1);
        if (second.source == Source::Midi) second.midiNumber = std::min(127, second.midiNumber + 1);
        if (second.source == Source::Internal && endsWith(second.sourcePath, "/x"))
            second.sourcePath = second.sourcePath.substr(0, second.sourcePath.size() - 2) + "/y";
        it.xyInputs.push_back(second);
    }
}

void Runner::setInteractions(const std::vector<Interaction> &list, const std::vector<Group> &groups)
{
    m_groups = groups;
    for (const Group &g : m_groups) m_nextGroupId = std::max(m_nextGroupId, g.id + 1);
    for (Group &g : m_groups)
        if (!g.id) g.id = m_nextGroupId++;
    setInteractions(list);
}

void Runner::setInteractions(const std::vector<Interaction> &list)
{
    for (const Interaction &it : list) {
        const auto old = std::find_if(m_interactions.begin(), m_interactions.end(), [&](const Interaction &x) { return x.id == it.id; });
        if (old == m_interactions.end()) continue;
        if (!sameInputBinding(*old, it) || !sameXyInput(*old, it) || old->mode != it.mode)
            m_run.erase(it.id);
        else if (old->conditions != it.conditions || old->conditionsAll != it.conditionsAll) {
            if (const auto run = m_run.find(it.id); run != m_run.end()) {
                run->second.lastInternal = std::numeric_limits<double>::quiet_NaN();
                run->second.lastColorValid = false;
            }
        }
    }
    m_interactions = list;
    nameInteractions(m_interactions);
    // Groups whose parent is gone (or that would hold themselves) go to the top level; so do interactions of a gone group
    for (Group &g : m_groups) {
        const auto parent = std::find_if(m_groups.begin(), m_groups.end(), [&](const Group &x) { return x.id == g.parent; });
        if (parent == m_groups.end() || g.parent == g.id) g.parent = 0;
    }
    for (Interaction &it : m_interactions)
        if (it.group && std::none_of(m_groups.begin(), m_groups.end(), [&](const Group &g) { return g.id == it.group; })) it.group = 0;
    for (const Interaction &it : m_interactions) m_nextId = std::max(m_nextId, it.id + 1);
    for (Interaction &it : m_interactions)
        if (!it.id) it.id = m_nextId++;
    // Those gone: their state goes; those that stay keep theirs (a fader held is not let go by an edit)
    for (auto r = m_run.begin(); r != m_run.end();) {
        const bool kept = std::any_of(m_interactions.begin(), m_interactions.end(), [&](const Interaction &it) { return it.id == r->first; });
        r = kept ? std::next(r) : m_run.erase(r);
    }
}

std::uint64_t Runner::addInteraction(const Interaction &it)
{
    Interaction n = it;
    n.id = m_nextId++;
    m_interactions.push_back(n);
    nameInteractions(m_interactions);
    return n.id;
}

bool Runner::setInteraction(const Interaction &it)
{
    const auto f = std::find_if(m_interactions.begin(), m_interactions.end(), [&](const Interaction &x) { return x.id == it.id; });
    if (f == m_interactions.end()) return false;
    // (its filters: each one's state is kept, made again when it becomes another kind of filter)
    const bool sourceChanged = !sameInputBinding(*f, it) || !sameXyInput(*f, it) || f->mode != it.mode;
    // An Action's test changed: tried again on the source's current value, from the answer it had (so that the change itself can make it
    // true, or false)
    const bool testChanged = f->conditions != it.conditions || f->conditionsAll != it.conditionsAll;
    *f = it;
    nameInteractions(m_interactions);
    if (sourceChanged) m_run.erase(it.id); // starts again from what comes next
    else if (testChanged)
        if (const auto run = m_run.find(it.id); run != m_run.end()) {
            run->second.lastInternal = std::numeric_limits<double>::quiet_NaN();
            run->second.lastColorValid = false;
        }
    return true;
}

bool Runner::removeInteraction(std::uint64_t id)
{
    const auto n = m_interactions.size();
    m_interactions.erase(std::remove_if(m_interactions.begin(), m_interactions.end(), [id](const Interaction &x) { return x.id == id; }),
                         m_interactions.end());
    if (n == m_interactions.size()) return false;
    m_run.erase(id);
    return true;
}

void Runner::reset()
{
    m_run.clear();
    m_graphTargets.clear();
    m_graphLastOutputs.clear();
    m_graphProcessor.configure({});
    m_graphProcessor.configure(m_graph);
    std::lock_guard<std::mutex> lock(m_eventsMutex);
    m_events.clear();
}

void Runner::invalidateOutputs(std::string_view prefix)
{
    for (const auto &it : m_interactions)
        if (!it.holder && std::string_view(it.path).substr(0, prefix.size()) == prefix)
            if (const auto run = m_run.find(it.id); run != m_run.end()) run->second.lastOut.reset();
    for (const auto &node : m_graph.nodes)
        if (node.kind == Graph::Kind::Destination && !node.settings.holder &&
            std::string_view(node.settings.path).substr(0, prefix.size()) == prefix)
            m_graphLastOutputs.erase(node.id);
}

void Runner::remapControlEvents(const std::function<void(std::string &)> &remap)
{
    std::lock_guard<std::mutex> lock(m_eventsMutex);
    for (auto &event : m_events)
        if (event.source == Source::Internal) remap(event.address);
}

// ---------------------------------------------------------------------------
// The graph
// ---------------------------------------------------------------------------
bool Runner::setGraph(const Graph &graph, std::string *error)
{
    if (!m_graphProcessor.configure(graph, error)) return false;
    for (auto at = m_graphTargets.begin(); at != m_graphTargets.end();) {
        const auto node = std::find_if(graph.nodes.begin(), graph.nodes.end(), [&](const Graph::Node &n) { return n.id == at->first; });
        const auto old = std::find_if(m_graph.nodes.begin(), m_graph.nodes.end(), [&](const Graph::Node &n) { return n.id == at->first; });
        if (node == graph.nodes.end() || old == m_graph.nodes.end() || interaction::toJson(node->settings) != interaction::toJson(old->settings))
            at = m_graphTargets.erase(at);
        else ++at;
    }
    m_graph = graph;
    ++m_graphRevision;
    m_graphLastOutputs.clear();
    return true;
}

// Continuous scalar graph path. Event/action and compound-value support is deliberately kept separate until its edge-preservation tests
// are complete.
void Runner::stepGraph(double dt, const std::vector<Event> &events, Audio &audio)
{
    using Kind = Graph::Kind;
    for (const Graph::Node &node : m_graph.nodes) {
        if (node.kind != Kind::Source || !node.settings.enabled) continue;
        const Interaction &source = node.settings;
        if (node.mapping) {
            // A Mapping of the list, reused: its result, or its result after its shared filters ("shared")
            const auto definition = std::find_if(m_interactions.begin(), m_interactions.end(),
                                                 [&](const Interaction &it) { return it.id == node.mapping; });
            const auto run = m_run.find(node.mapping);
            const auto value = run == m_run.end() ? std::optional<double>{}
                               : source.sourcePath == "shared" ? run->second.shared.output()
                                                               : run->second.lastOut;
            if (definition != m_interactions.end() && definition->enabled && !definition->isAction() && value)
                m_graphProcessor.input(node.id, *value);
            else m_graphProcessor.clearInput(node.id);
        } else if (source.source == Source::Internal) {
            double value = 0;
            if (m_host.read(source.sourceHolder, source.sourcePath, &value)) m_graphProcessor.input(node.id, value);
            else m_graphProcessor.clearInput(node.id);
        } else if (source.source == Source::Audio) {
            const double value = source.audioFeature == AudioFeature::Hit ? m_graphProcessor.hit(node.id, audio.fluxOf(source.audioInput), dt)
                                                                          : audio.value(source);
            m_graphProcessor.input(node.id, value);
        }
    }
    const auto revision = m_graphRevision;
    const auto write = [&](bool eventOnly) {
        for (const Graph::Node &node : m_graph.nodes) {
            if (node.kind != Kind::Destination || !node.settings.enabled || (eventOnly && !m_graphProcessor.eventOutput(node.id))) continue;
            const Interaction target = node.settings;
            const auto value = m_graphProcessor.value(node.id);
            if (!value) {
                m_graphLastOutputs.erase(node.id);
                m_graphTargets.erase(node.id);
                continue;
            }
            const auto last = m_graphLastOutputs.find(node.id);
            const bool eachFrame = !target.holder && m_host.rewritesEachFrame(target.path);
            if (!eventOnly && !eachFrame && last != m_graphLastOutputs.end() && std::abs(last->second - *value) <= 1e-9) continue;
            if (!target.holder && m_host.writeOutput(target.path, *value, false)) {
                m_graphLastOutputs[node.id] = *value;
                continue;
            }
            m_graphLastOutputs[node.id] = *value;
            if (target.holder && !m_host.writable(target.holder)) continue;
            Info info;
            if (!m_host.info(target.holder, target.path, &info) || !(info.access & Info::Write)) continue;
            TargetState &state = m_graphTargets[node.id];
            double current = 0;
            m_host.read(target.holder, target.path, &current);
            bool wrote = false;
            if (info.isNumber()) {
                if (const auto wanted = state.numberToWrite(target, *value, current, tolerance(info)))
                    wrote = m_host.write(target.holder, target.path, Value(*wanted));
            } else if (info.type == Info::Type::Bool) {
                if ((current >= .5) != (*value >= .5)) wrote = m_host.write(target.holder, target.path, Value(*value >= .5));
            } else if (info.type == Info::Type::Choice && !info.choices.empty()) {
                const double lastChoice = double(info.choices.size() - 1);
                const int index = int(std::round(std::clamp(*value, 0., lastChoice)));
                if (int(std::lround(current)) != index)
                    wrote = m_host.write(target.holder, target.path, Value(info.choices[std::size_t(index)]));
            } else if (info.type == Info::Type::Trigger) {
                const bool above = *value > .5, fire = above && !state.above;
                state.above = above;
                if (fire) wrote = m_host.write(target.holder, target.path, Value());
            }
            if (revision != m_graphRevision) return false; // a write changed the graph: what it was is gone
            if (wrote && target.holder) m_host.written(target.holder, target.path);
        }
        return true;
    };
    // Preserve every external edge through stateless paths. Timed filters advance once below, using the frame duration rather than one
    // duration per event.
    for (const Event &event : events) {
        m_graphProcessor.clearEvent();
        for (const Graph::Node &node : m_graph.nodes)
            if (node.kind == Kind::Source && !node.mapping && node.settings.enabled && node.settings.matches(event) && event.colorComponents == 0)
                m_graphProcessor.input(node.id, event.value);
        m_graphProcessor.step(0, true);
        if (!write(true)) return;
    }
    m_graphProcessor.clearEvent();
    m_graphProcessor.step(dt);
    write(false);
}

// ---------------------------------------------------------------------------
// A document
// ---------------------------------------------------------------------------
std::string Runner::toJson() const
{
    json::Json root = json::Json::object();
    json::Json list = json::Json::array();
    for (const Interaction &it : m_interactions) list.push_back(json::write(it));
    root["interactions"] = std::move(list);
    if (!m_groups.empty()) {
        json::Json groups = json::Json::array();
        for (const Group &g : m_groups) groups.push_back(json::write(g));
        root["interaction_groups"] = std::move(groups);
    }
    root["interaction_graph"] = json::write(m_graph);
    return json::dump(root);
}

bool Runner::load(std::string_view text, std::string *error)
{
    const auto fail = [&](const char *why) {
        if (error) *error = why;
        return false;
    };
    if (text.size() > kMaxDocumentBytes) return fail("Document too large");
    const std::optional<json::Json> parsed = json::parse(text);
    if (!parsed || !parsed->is_object()) return fail("Not a JSON object within the limits");
    const json::Json &root = *parsed;
    const auto arrayAt = [&](const char *k) -> const json::Json * {
        const auto it = root.find(k);
        return it != root.end() && it->is_array() ? &*it : nullptr;
    };
    std::vector<Interaction> interactions;
    if (const json::Json *list = arrayAt("interactions")) {
        if (list->size() > kMaxInteractions) return fail("Too many interactions");
        for (const json::Json &v : *list) {
            Interaction it;
            if (!json::read(v, &it)) return fail("An interaction is past a limit");
            if (std::any_of(interactions.begin(), interactions.end(), [&](const Interaction &x) { return x.id == it.id; }))
                it.id = 0; // given one
            interactions.push_back(std::move(it));
        }
    }
    std::vector<Group> groups;
    if (const json::Json *list = arrayAt("interaction_groups")) {
        if (list->size() > kMaxGroups) return fail("Too many groups");
        for (const json::Json &v : *list) {
            Group g;
            if (!json::read(v, &g)) return fail("A group is past a limit");
            groups.push_back(std::move(g));
        }
    }
    Graph graph;
    if (const auto it = root.find("interaction_graph"); it != root.end()) {
        std::string why;
        if (!json::read(*it, &graph, &why)) {
            if (error) *error = "Interaction graph: " + why;
            return false;
        }
    }
    // Everything read: now applied
    if (!setGraph(graph, error)) return false;
    setInteractions(interactions, groups);
    return true;
}

// ---------------------------------------------------------------------------
// The events
// ---------------------------------------------------------------------------
void Runner::push(const Event &e)
{
    if (m_events.size() < kMaxEvents) m_events.push_back(e);
    else m_dropped.fetch_add(1, std::memory_order_relaxed);
}

void Runner::feed(const Event &e)
{
    std::lock_guard<std::mutex> lock(m_eventsMutex);
    push(e);
    if (!m_learn || (m_learnKind && e.source != *m_learnKind)) return;
    if (e.source == Source::Keyboard && e.value < 0.5) return; // a key: when pressed
    for (Event &x : m_learned)
        if (x.source == e.source && x.holder == e.holder && x.address == e.address && x.port == e.port && x.channel == e.channel && x.message == e.message &&
            x.number == e.number && x.argument == e.argument) {
            x.value = e.value;
            x.color = e.color;
            x.colorComponents = e.colorComponents; // the tuple after a scalar argument 0
            return;
        }
    if (m_learned.empty()) m_learnElapsed = 0;
    if (m_learned.size() < 32) m_learned.push_back(e);
}

void Runner::feedControlAction(const std::string &path, double value)
{
    // The list is read under the application's lock (held by the caller), the queue under the runner's
    for (const Interaction &interaction : m_interactions) {
        if (!interaction.enabled || !interaction.isAction() || interaction.source != Source::Internal || interaction.sourceHolder != 0 ||
            interaction.sourcePath != path)
            continue;
        Event event;
        event.source = Source::Internal;
        event.address = path;
        event.value = value;
        std::lock_guard<std::mutex> lock(m_eventsMutex);
        push(event);
        break;
    }
}

void Runner::setLearning(bool on, std::optional<Source> kind)
{
    std::lock_guard<std::mutex> lock(m_eventsMutex);
    m_learn = on;
    m_learnKind = kind;
    m_learned.clear();
    m_learnElapsed = 0;
}

bool Runner::learning() const
{
    std::lock_guard<std::mutex> lock(m_eventsMutex);
    return m_learn;
}

std::vector<Event> Runner::takeLearned(double settleSeconds)
{
    std::lock_guard<std::mutex> lock(m_eventsMutex);
    if (m_learned.empty() || m_learnElapsed < settleSeconds) return {};
    std::vector<Event> out;
    out.swap(m_learned);
    return out;
}

// ---------------------------------------------------------------------------
// The chains, each frame
// ---------------------------------------------------------------------------
void Runner::step(double dt)
{
    std::vector<Event> events;
    {
        std::lock_guard<std::mutex> lock(m_eventsMutex);
        events.swap(m_events);
        if (!m_learned.empty() && std::isfinite(dt) && dt > 0) m_learnElapsed += dt;
    }
    Audio audio{m_host};
    if (m_interactions.empty()) {
        if (!m_graph.nodes.empty()) stepGraph(dt, events, audio);
        return;
    }
    // An Envelope filter that takes its four numbers from an ADSR control (its Attack, Decay, Sustain, Release follow it)
    {
        const auto follow = [this](std::vector<Stage> &stages) {
            for (Stage &stage : stages) {
                if (stage.kind != filter::Kind::Envelope || stage.adsrControl.empty()) continue;
                std::array<double, 4> adsr{};
                if (!m_host.adsr(stage.adsrControl, &adsr)) continue;
                stage.a = std::max(0.001, adsr[0]);
                stage.b = std::max(0.001, adsr[1]);
                stage.c = adsr[2];
                stage.d = std::max(0.001, adsr[3]);
            }
        };
        for (Interaction &linked : m_interactions) {
            follow(linked.filters);
            follow(linked.sharedFilters);
            for (Interaction &child : linked.xyInputs) follow(child.filters);
        }
    }
    std::vector<double> values; // reused from one Action to the next: no allocation each frame
    for (const Interaction &it : m_interactions) {
        if (it.enabled && it.isAction() && it.xyInputs.empty()) {
            Run &run = m_run[it.id];
            // Each value the source gives, in order (a key pressed then let go in one frame: both), in its own units
            values.clear();
            if (it.source == Source::Audio) {
                values.push_back(audio.value(it, run.proc, dt));
            } else if (it.source == Source::Internal) {
                const bool control = it.sourceHolder == 0 && startsWith(it.sourcePath, "control/");
                if (control) {
                    for (const Event &event : events) {
                        if (event.source == Source::Internal && event.address == it.sourcePath) {
                            run.lastInternal = event.value;
                            values.push_back(event.value);
                        }
                    }
                }
                double x = 0;
                if (m_host.read(it.sourceHolder, it.sourcePath, &x) && std::isfinite(x) && !(x == run.lastInternal)) {
                    const auto oscOnly = [](const std::vector<Consequence> &actions) {
                        return std::all_of(actions.begin(), actions.end(), [](const Consequence &action) { return action.sendsOsc(); });
                    };
                    const bool initialOsc = control && !std::isfinite(run.lastInternal) && oscOnly(it.onTrue) && oscOnly(it.onFalse);
                    run.lastInternal = x;
                    if (!initialOsc) values.push_back(x);
                }
            } else {
                for (const Event &e : events)
                    if (it.matches(e)) values.push_back(e.value);
            }
            for (const double x : values) {
                if (!std::isfinite(x)) continue;
                run.proc.input(it, x); // shown (In)
                if (it.conditions.empty()) { // no test: each value the source gives does the "if true" actions
                    run.actionMet = true;
                    for (const Consequence &c : it.onTrue) m_host.runConsequence(c, x);
                    m_host.fired(it.id, true);
                    continue;
                }
                const bool met = it.conditionsMet(x);
                const bool first = !run.actionMet;
                if (!first && *run.actionMet == met) continue; // only when the answer changes
                run.actionMet = met;
                if (first && !met) continue; // nothing was true before: nothing to undo
                for (const Consequence &c : met ? it.onTrue : it.onFalse) m_host.runConsequence(c, x);
                m_host.fired(it.id, met);
            }
            continue;
        }
        if (!it.enabled || (it.isAction() && it.xyInputs.empty()) || (it.path.empty() && !it.xyInputs.empty())) continue;
        Run &run = m_run[it.id];
        if (!it.xyInputs.empty()) {
            std::array<Info, 2> axes{};
            bool valid = true;
            for (std::size_t axis = 0; axis < 2; ++axis) {
                Info &info = axes[axis];
                valid = valid && m_host.info(it.holder, it.path + (axis ? "/y" : "/x"), &info) && info.pointComponent == int(axis) &&
                        info.isNumber() && (info.access & Info::Write);
            }
            if (!valid) continue; // no partial write to a replaced source or FX
            const auto evaluate = [&](const Interaction &input, Processor &proc, TargetState &targetState, std::optional<double> &lastOut,
                                      double &lastInternal, std::size_t axis) -> std::optional<double> {
                if (!input.enabled) return std::nullopt;
                bool freshInput = false;
                if (input.source == Source::Audio) {
                    proc.input(input, audio.value(input, proc, dt));
                    freshInput = true;
                } else if (input.source == Source::Internal) {
                    double raw = 0;
                    if (m_host.read(input.sourceHolder, input.sourcePath, &raw) && std::isfinite(raw) && raw != lastInternal) {
                        lastInternal = raw;
                        proc.input(input, raw);
                        freshInput = true;
                    }
                } else
                    for (const Event &event : events)
                        if (input.matches(event) && event.colorComponents == 0) {
                            proc.input(input, event.value); // raw XY units; never an RGB byte conversion
                            freshInput = true;
                        }
                const auto output = proc.step(input, dt);
                if (!output) return std::nullopt;
                const bool changed = freshInput || !lastOut || std::abs(*lastOut - *output) > 1e-9;
                lastOut = output;
                if (!changed) return std::nullopt;
                double current = 0;
                m_host.read(it.holder, it.path + (axis ? "/y" : "/x"), &current);
                return targetState.numberToWrite(input, *output, current, tolerance(axes[axis]));
            };
            const auto x = evaluate(it, run.proc, run.target, run.lastOut, run.lastInternal, 0);
            const auto y = evaluate(it.xyInputs.front(), run.xyY, run.xyYTarget, run.xyYLastOut, run.xyYLastInternal, 1);
            if (it.holder && !m_host.writable(it.holder)) continue;
            for (std::size_t axis = 0; axis < 2; ++axis) {
                const auto &value = axis ? y : x;
                const std::string path = it.path + (axis ? "/y" : "/x");
                if (value && std::isfinite(*value) && m_host.write(it.holder, path, Value(*value)) && it.holder) m_host.written(it.holder, path);
            }
            continue;
        }
        bool fresh = false;
        // Stateless trigger mappings keep every edge of a batch. Continuous values and filters still advance once a frame with the full dt
        Info targetInfo;
        const bool hasTarget = m_host.info(it.holder, it.path, &targetInfo);
        const bool eventTrigger = !it.movesOverTime() && hasTarget && targetInfo.type == Info::Type::Trigger;
        // A Toggle counts each press, even several in a frame: the chain takes each value as it comes
        const bool eachValue = eventTrigger || std::any_of(it.filters.begin(), it.filters.end(), [](const Stage &f) {
                                   return f.enabled && f.kind == filter::Kind::Toggle;
                               });
        // A whole colour: each channel through the chain, but a Toggle (a channel is not pressed)
        const auto colorChain = [](const Interaction &from) {
            Interaction chain = from;
            chain.filters.insert(chain.filters.begin(), from.sharedFilters.begin(), from.sharedFilters.end());
            chain.filters.erase(std::remove_if(chain.filters.begin(), chain.filters.end(),
                                               [](const Stage &f) { return f.kind == filter::Kind::Toggle; }),
                                chain.filters.end());
            return chain;
        };
        Interaction shared;
        shared.filters = it.sharedFilters;
        const auto feedValue = [&](double value) {
            if (const auto common = run.shared.input(shared, value)) run.proc.input(it, *common);
        };
        unsigned rises = 0;
        if (it.source == Source::Audio) {
            feedValue(audio.value(it, run.proc, dt));
            fresh = true;
        } else if (it.source == Source::Internal) {
            double x = 0;
            if (m_host.read(it.sourceHolder, it.sourcePath, &x)) {
                if (std::isfinite(x) && !(x == run.lastInternal)) {
                    run.lastInternal = x;
                    feedValue(x);
                    fresh = true;
                }
            } else {
                // A whole colour followed (its address without /r /g /b, with an /a): as an OSC colour, each channel goes through its own
                // chain, one interaction for the three of them
                if (run.colorPathsFor != it.sourcePath) { // the addresses of its channels, made once
                    run.colorPathsFor = it.sourcePath;
                    for (std::size_t c = 0; c < 4; ++c) run.colorPaths[c] = channelPath(it.sourcePath, c);
                }
                std::array<double, 4> now{{0, 0, 0, 1}};
                bool whole = true;
                for (std::size_t c = 0; c < 3; ++c) {
                    Info info;
                    whole = whole && m_host.info(it.sourceHolder, run.colorPaths[c], &info) && info.isNumber() && (info.access & Info::Read) &&
                            m_host.read(it.sourceHolder, run.colorPaths[c], &now[c]);
                }
                if (whole) {
                    Info alpha;
                    const int n = m_host.info(it.sourceHolder, run.colorPaths[3], &alpha) && alpha.isNumber() &&
                                          m_host.read(it.sourceHolder, run.colorPaths[3], &now[3])
                                      ? 4
                                      : 3;
                    for (std::size_t c = 0; c < std::size_t(n); ++c) now[c] = std::clamp(now[c], 0.0, 1.0);
                    if (!run.lastColorValid || now != run.lastColor) {
                        run.lastColorValid = true;
                        run.lastColor = now;
                        feedValue(now[0]); // what the scalar chain shows, as an OSC colour gives its first channel
                        run.color = now;
                        run.colorComponents = n;
                        const Interaction chain = colorChain(it);
                        for (std::size_t c = 0; c < 4; ++c) run.channels[c].input(chain, now[c]);
                        fresh = true;
                    }
                }
            }
        } else {
            for (const Event &e : events)
                if (it.matches(e)) {
                    feedValue(e.value);
                    if (eachValue) {
                        const auto value = run.proc.step(it, 0);
                        if (eventTrigger) {
                            const bool above = value && *value > 0.5;
                            if (above && !run.target.above) ++rises;
                            run.target.above = above;
                        }
                    }
                    run.color = e.color;
                    run.colorComponents = e.colorComponents;
                    if (e.colorComponents >= 3) { // a whole colour: each channel through its own chain (no toggle)
                        const Interaction chain = colorChain(it);
                        for (std::size_t c = 0; c < 4; ++c) run.channels[c].input(chain, e.color[c]);
                    }
                    fresh = true;
                }
        }
        if (const auto value = run.shared.advance(shared, dt)) run.proc.input(it, *value);
        const std::optional<double> out = run.proc.step(it, dt);
        if (!out) continue;
        // A whole colour: its channels move on too (a filter keeps moving them after the last message); the alpha without the master
        bool colorMoved = false;
        if (run.colorComponents >= 3) {
            Interaction chain = colorChain(it);
            for (std::size_t c = 0; c < 4; ++c) {
                if (c == 3) chain.master = 1;
                const std::optional<double> o = run.channels[c].step(chain, dt);
                if (o && (!run.channelOut[c] || std::abs(*run.channelOut[c] - *o) > 1e-9)) colorMoved = true;
                run.channelOut[c] = o;
            }
        }
        const bool changed = fresh || colorMoved || !run.lastOut || std::abs(*run.lastOut - *out) > 1e-9;
        run.lastOut = out;
        const bool eachFrame = !it.holder && m_host.rewritesEachFrame(it.path);
        if (!changed && !eachFrame) continue; // nothing new: the target is left to whatever else moves it
        if (!it.holder && m_host.writeOutput(it.path, *out, false)) continue;
        if (it.path.empty()) continue; // no target yet: its source and its filters still shown moving
        if (it.holder && !m_host.writable(it.holder)) continue; // a locked holder is left alone
        if (!hasTarget) {
            // A colour has four scalar entries, but OSC and the colour pickers expose the group's address: the group is resolved here
            std::array<Info, 4> channels{};
            std::array<bool, 4> present{};
            for (std::size_t c = 0; c < 4; ++c) present[c] = m_host.info(it.holder, channelPath(it.path, c), &channels[c]);
            bool valid = true;
            for (std::size_t c = 0; c < 3; ++c) valid = valid && present[c] && (channels[c].access & Info::Write) && channels[c].isNumber();
            if (!valid) continue;
            // A whole colour (OSC 'r', three / four numbers): each channel through its own chain, then the target, with a pick-up on the
            // whole colour. Alpha only with Map alpha and a fourth channel (some senders fill an unused alpha with zero). A single number:
            // a grey, through the usual chain.
            const bool whole = run.colorComponents >= 3;
            const int n = whole && it.colorMapAlpha && run.colorComponents >= 4 && present[3] && (channels[3].access & Info::Write) ? 4 : 3;
            std::array<double, 4> want{{0, 0, 0, 1}}, current{{0, 0, 0, 1}};
            bool ready = true;
            for (std::size_t c = 0; c < std::size_t(n); ++c) {
                const std::optional<double> o = whole ? run.channelOut[c] : out;
                if (!o) ready = false;
                want[c] = std::clamp(o.value_or(0), 0.0, 1.0);
                m_host.read(it.holder, channelPath(it.path, c), &current[c]);
            }
            if (!ready) continue;
            const std::optional<std::array<double, 4>> w = run.colorTarget.toWrite(it, want, current, n, 0.004);
            if (!w) continue;
            for (std::size_t c = 0; c < std::size_t(n); ++c) {
                const std::string path = channelPath(it.path, c);
                if (std::abs(current[c] - (*w)[c]) > 1e-6 && m_host.write(it.holder, path, Value((*w)[c])) && it.holder)
                    m_host.written(it.holder, path);
            }
            continue;
        }
        if (!(targetInfo.access & Info::Write)) continue;
        bool wrote = false;
        double current = 0;
        switch (targetInfo.type) {
        case Info::Type::Float:
        case Info::Type::Int:
            m_host.read(it.holder, it.path, &current);
            if (const std::optional<double> v = run.target.numberToWrite(it, *out, current, tolerance(targetInfo)))
                wrote = m_host.write(it.holder, it.path, Value(*v));
            break;
        case Info::Type::Bool: {
            const bool on = *out >= 0.5;
            m_host.read(it.holder, it.path, &current);
            if (on != (current >= 0.5)) wrote = m_host.write(it.holder, it.path, Value(on));
            break;
        }
        case Info::Type::Choice: {
            if (targetInfo.choices.empty()) break;
            const int n = int(targetInfo.choices.size());
            const int k = std::clamp(int(std::lround(*out)), 0, n - 1); // the one of that index
            if (!run.choiceSet || k != run.lastChoice) {
                run.choiceSet = true;
                run.lastChoice = k;
                wrote = m_host.write(it.holder, it.path, Value(targetInfo.choices[std::size_t(k)]));
            }
            break;
        }
        case Info::Type::Trigger: {
            const bool above = *out > 0.5;
            if (above && !run.target.above) ++rises;
            run.target.above = above;
            // An action may reload its source: its address is resolved again for each edge
            for (unsigned edge = 0; edge < rises; ++edge) wrote = m_host.write(it.holder, it.path, Value()) || wrote;
            break;
        }
        case Info::Type::Text: break;
        }
        if (wrote && it.holder) m_host.written(it.holder, it.path); // a fade running on it lets go
    }
    if (!m_graph.nodes.empty()) stepGraph(dt, events, audio);
}

// ---------------------------------------------------------------------------
// What is shown and asked
// ---------------------------------------------------------------------------
bool Runner::levels(std::uint64_t id, double *level, double *output, double *curveIn) const
{
    const auto r = m_run.find(id);
    if (r == m_run.end() || !r->second.proc.level()) return false;
    if (level) *level = r->second.shared.level().value_or(*r->second.proc.level());
    if (output) *output = r->second.proc.output().value_or(*r->second.proc.level());
    if (curveIn) *curveIn = r->second.proc.curveInput().value_or(*r->second.proc.level());
    return true;
}

void Runner::sampleLevels(std::vector<Telemetry> *out) const
{
    if (!out) return;
    // The caller's capacity reused; only numbers copied, never curves
    out->clear();
    out->reserve(m_run.size());
    for (const auto &[id, run] : m_run) {
        const auto level = run.shared.level() ? run.shared.level() : run.proc.level();
        if (!level && !run.xyY.level()) continue;
        const double x = level.value_or(0);
        Telemetry &activity = out->emplace_back();
        activity.id = id;
        activity.input = x;
        activity.output = run.proc.output().value_or(x);
        activity.curveInput = run.proc.curveInput().value_or(x);
        if (run.actionMet) activity.met = *run.actionMet ? 1 : 0;
        activity.stages = run.proc.stageOutputs();
        activity.yStages = run.xyY.stageOutputs();
        if (const auto y = run.xyY.level()) {
            activity.hasY = true;
            activity.yInput = *y;
            activity.yOutput = run.xyY.output().value_or(*y);
            activity.yCurveInput = run.xyY.curveInput().value_or(*y);
        }
    }
    std::sort(out->begin(), out->end(), [](const Telemetry &a, const Telemetry &b) { return a.id < b.id; });
}

bool Runner::oscAddressClaimed(const std::string &address) const
{
    return std::any_of(m_graph.nodes.begin(), m_graph.nodes.end(),
                       [&](const Graph::Node &node) {
                           return node.kind == Graph::Kind::Source && node.settings.enabled && node.settings.source == Source::Osc &&
                                  !node.settings.oscAddress.empty() && node.settings.oscAddress == address;
                       }) ||
           std::any_of(m_interactions.cbegin(), m_interactions.cend(), [&](const Interaction &it) {
               const auto listens = [&](const Interaction &input) {
                   return input.enabled && input.source == Source::Osc && !input.oscAddress.empty() && input.oscAddress == address;
               };
               return it.enabled && (listens(it) || (!it.xyInputs.empty() && listens(it.xyInputs.front())));
           });
}

bool Runner::wantsMidi() const
{
    const bool wanted = std::any_of(m_graph.nodes.begin(), m_graph.nodes.end(),
                                    [](const Graph::Node &node) {
                                        return node.kind == Graph::Kind::Source && node.settings.enabled &&
                                               node.settings.source == Source::Midi;
                                    }) ||
                        std::any_of(m_interactions.begin(), m_interactions.end(), [](const Interaction &it) {
                            return it.enabled && (it.source == Source::Midi ||
                                                  (!it.xyInputs.empty() && it.xyInputs.front().source == Source::Midi));
                        });
    return wanted || learning();
}

std::optional<double> Runner::lastOutput(std::uint64_t id) const
{
    const auto r = m_run.find(id);
    return r == m_run.end() ? std::nullopt : r->second.lastOut;
}

std::optional<double> Runner::sharedOutput(std::uint64_t id) const
{
    const auto r = m_run.find(id);
    return r == m_run.end() ? std::nullopt : r->second.shared.output();
}

} // namespace pxs::core::interaction
