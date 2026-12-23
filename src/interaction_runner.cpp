// The interactions run (pxs/core/interaction/runner.h): their list, their sources' events, their document and what is shown of them. The chains
// stepped each frame are in interaction_runner_step.cpp, the graph in interaction_runner_graph.cpp, the host's defaults in interaction_host.cpp.
#include <pxs/core/interaction/runner.h>

#include "interaction_json.h"
#include "interaction_runner_detail.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <unordered_map>
#include <unordered_set>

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

} // namespace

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

// What is asked while a step runs is kept and made when it ends, in the order it was asked (Deferred): the lists below are the ones that
// are made, and the public calls only choose between now and later
void Runner::assignGroups(const std::vector<Group> &groups)
{
    m_groups = groups;
    for (const Group &g : m_groups) m_nextGroupId = std::max(m_nextGroupId, g.id + 1);
    for (Group &g : m_groups)
        if (!g.id) g.id = m_nextGroupId++;
}

void Runner::setInteractions(const std::vector<Interaction> &list, const std::vector<Group> &groups)
{
    if (!m_deferred.running()) {
        assignGroups(groups);
        assign(list);
    } else
        m_deferred.later([this, list, groups] {
            assignGroups(groups);
            assign(list);
        });
}

void Runner::setInteractions(const std::vector<Interaction> &list)
{
    if (!m_deferred.running()) assign(list);
    else m_deferred.later([this, list] { assign(list); });
}

void Runner::assign(const std::vector<Interaction> &list)
{
    std::unordered_map<std::uint64_t, const Interaction *> before;
    for (const Interaction &it : m_interactions) before.emplace(it.id, &it);
    for (const Interaction &it : list) {
        const auto found = before.find(it.id);
        if (found == before.end()) continue;
        const Interaction *old = found->second;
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
        if (parent == m_groups.end()) g.parent = 0;
    }
    for (Group &g : m_groups) {
        std::uint64_t up = g.parent;
        for (std::size_t k = 0; up && up != g.id && k < m_groups.size(); ++k) // (a loop further up is cut at one of its own)
            up = std::find_if(m_groups.begin(), m_groups.end(), [&](const Group &x) { return x.id == up; })->parent;
        if (up == g.id) g.parent = 0;
    }
    for (Interaction &it : m_interactions)
        if (it.group && std::none_of(m_groups.begin(), m_groups.end(), [&](const Group &g) { return g.id == it.group; })) it.group = 0;
    for (const Interaction &it : m_interactions) m_nextId = std::max(m_nextId, it.id + 1);
    for (Interaction &it : m_interactions)
        if (!it.id) it.id = m_nextId++;
    wake();
    // Those gone: their state goes; those that stay keep theirs (a fader held is not let go by an edit)
    std::unordered_set<std::uint64_t> kept;
    for (const Interaction &it : m_interactions) kept.insert(it.id);
    std::erase_if(m_run, [&](const auto &run) { return !kept.count(run.first); });
}

std::uint64_t Runner::addInteraction(const Interaction &it)
{
    if (m_interactions.size() + m_pending.size() >= kMaxInteractions) return 0; // one more could not be read back from a document
    Interaction n = it;
    n.id = m_nextId++; // known now, whenever it joins the list
    if (m_deferred.running()) m_pending.insert(n.id); // a set or a remove asked meanwhile finds it
    m_deferred.later([this, n] {
        m_pending.erase(n.id);
        m_interactions.push_back(n);
        nameInteractions(m_interactions);
        wake();
    });
    return n.id;
}

bool Runner::exists(std::uint64_t id) const
{
    return m_pending.count(id) || std::any_of(m_interactions.begin(), m_interactions.end(), [id](const Interaction &x) { return x.id == id; });
}

bool Runner::setInteraction(const Interaction &it)
{
    if (!exists(it.id)) return false;
    m_deferred.later([this, it] { replace(it); });
    return true;
}

void Runner::replace(const Interaction &it)
{
    const auto f = std::find_if(m_interactions.begin(), m_interactions.end(), [&](const Interaction &x) { return x.id == it.id; });
    if (f == m_interactions.end()) return; // removed by what was asked before
    // (its filters: each one's state is kept, made again when it becomes another kind of filter)
    const bool sourceChanged = !sameInputBinding(*f, it) || !sameXyInput(*f, it) || f->mode != it.mode;
    // An Action's test changed: tried again on the source's current value, from the answer it had (so that the change itself can make it
    // true, or false)
    const bool testChanged = f->conditions != it.conditions || f->conditionsAll != it.conditionsAll;
    *f = it;
    nameInteractions(m_interactions);
    wake();
    if (sourceChanged) m_run.erase(it.id); // starts again from what comes next
    else if (testChanged)
        if (const auto run = m_run.find(it.id); run != m_run.end()) {
            run->second.lastInternal = std::numeric_limits<double>::quiet_NaN();
            run->second.lastColorValid = false;
        }
}

bool Runner::removeInteraction(std::uint64_t id)
{
    if (!exists(id)) return false;
    m_deferred.later([this, id] {
        m_interactions.erase(std::remove_if(m_interactions.begin(), m_interactions.end(), [id](const Interaction &x) { return x.id == id; }),
                             m_interactions.end());
        m_run.erase(id);
    });
    return true;
}

void Runner::reset()
{
    m_deferred.later([this] {
        m_run.clear();
        m_graphTargets.clear();
        m_graphLastOutputs.clear();
        m_graphProcessor.configure({});
        m_graphProcessor.configure(m_graph);
        std::lock_guard<std::mutex> lock(m_eventsMutex);
        m_events.clear();
    });
}

void Runner::invalidateOutputs(std::string_view prefix)
{
    m_deferred.later([this, prefix = std::string(prefix)] { forgetOutputs(prefix); });
}

void Runner::forgetOutputs(std::string_view prefix)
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
    // Everything read: a graph that does not compile is the one thing that can still refuse, found out before anything is changed
    if (!setGraph(graph, error)) return false;
    setInteractions(interactions, groups);
    m_deferred.later([this] { m_graphLastOutputs.clear(); }); // another document: every destination is written again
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
    {
        std::lock_guard<std::mutex> lock(m_eventsMutex);
        push(e);
        learn(e);
    }
    wake();
}

void Runner::learn(const Event &e)
{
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
        {
            std::lock_guard<std::mutex> lock(m_eventsMutex);
            push(event);
        }
        wake();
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

namespace {
bool movesAlone(const Interaction &it)
{
    if (!it.enabled) return false;
    return it.source == Source::Internal || it.source == Source::Audio || movesOverTime(it.filters) || movesOverTime(it.sharedFilters) ||
           std::any_of(it.xyInputs.begin(), it.xyInputs.end(), movesAlone);
}
} // namespace

bool Runner::needsFrames() const
{
    {
        std::lock_guard<std::mutex> lock(m_eventsMutex);
        if (!m_events.empty() || !m_learned.empty()) return true;
    }
    return std::any_of(m_interactions.begin(), m_interactions.end(), movesAlone) ||
           std::any_of(m_graph.nodes.begin(), m_graph.nodes.end(),
                       [](const Graph::Node &n) { return n.mapping || movesAlone(n.settings); });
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
