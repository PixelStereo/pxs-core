// The graph of the interactions run (pxs/core/interaction/graph.h): its sources read, its destinations written.
#include "interaction_runner_detail.h"

#include "interaction_json.h"

namespace pxs::core::interaction {

bool Runner::setGraph(const Graph &graph, std::string *error)
{
    if (!m_deferred.running()) return applyGraph(graph, error);
    // Compiled on a processor of its own to answer now; the one that runs takes it when the step is over
    GraphProcessor probe;
    if (!probe.configure(graph, error)) return false;
    m_deferred.later([this, graph] { applyGraph(graph, nullptr); });
    return true;
}

bool Runner::applyGraph(const Graph &graph, std::string *error)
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
    m_graphLastOutputs.clear();
    wake();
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
    const auto write = [&](bool eventOnly) {
        for (const Graph::Node &node : m_graph.nodes) {
            if (node.kind != Kind::Destination || !node.settings.enabled || (eventOnly && !m_graphProcessor.eventOutput(node.id))) continue;
            const Interaction &target = node.settings; // an edit asked by a write waits for the end of the step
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
                if (const auto wanted = state.numberToWrite(target, info.within(*value), current, tolerance(info)))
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
            if (wrote && target.holder) m_host.written(target.holder, target.path);
        }
    };
    // Preserve every external edge through stateless paths. Timed filters advance once below, using the frame duration rather than one
    // duration per event.
    for (const Event &event : events) {
        if (event.colorComponents) continue;
        m_graphProcessor.clearEvent();
        bool heard = false;
        for (const Graph::Node &node : m_graph.nodes)
            if (node.kind == Kind::Source && !node.mapping && node.settings.enabled && node.settings.matches(event)) {
                m_graphProcessor.input(node.id, event.value);
                heard = true;
            }
        if (!heard) continue; // no source of the graph listens to it
        m_graphProcessor.step(0, true);
        write(true);
    }
    m_graphProcessor.clearEvent();
    m_graphProcessor.step(dt);
    write(false);
}

} // namespace pxs::core::interaction
