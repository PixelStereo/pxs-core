// The interaction graph (pxs/core/interaction/graph.h): its validation and its run.
#include <pxs/core/interaction/graph.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>

namespace pxs::core::interaction {

bool Graph::compile(std::vector<std::size_t> *order, std::string *error) const
{
    auto fail = [&](const char *reason) {
        if (error) *error = reason;
        return false;
    };
    std::map<std::uint64_t, std::size_t> index;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (!nodes[i].id || !index.emplace(nodes[i].id, i).second) return fail("Duplicate or zero node ID");
        if (int(nodes[i].kind) < 0 || int(nodes[i].kind) > int(Kind::Select)) return fail("Invalid node kind");
    }
    std::vector<std::size_t> degree(nodes.size());
    std::vector<std::vector<std::size_t>> next(nodes.size());
    std::set<std::tuple<std::uint64_t, std::uint64_t, int>> unique;
    std::set<std::pair<std::uint64_t, int>> ports;
    for (const Edge &edge : edges) {
        const auto a = index.find(edge.from), b = index.find(edge.to);
        if (a == index.end() || b == index.end()) return fail("Missing cable endpoint");
        if (edge.port < 0 || edge.port >= 1024 || !ports.emplace(edge.to, edge.port).second) return fail("Invalid or occupied input port");
        if (!unique.emplace(edge.from, edge.to, edge.port).second) return fail("Duplicate cable");
        const Kind from = nodes[a->second].kind, to = nodes[b->second].kind;
        if ((int(to) < int(Kind::Add) && edge.port != 0) || ((to == Kind::Mix || to == Kind::Select) && edge.port > 1))
            return fail("Invalid input port");
        if (from == Kind::Destination || to == Kind::Source) return fail("Invalid cable direction");
        if (++degree[b->second] > 1 && int(to) < int(Kind::Add)) return fail("Multiple inputs require a combiner");
        if ((to == Kind::Mix || to == Kind::Select) && degree[b->second] > 2) return fail("This combiner accepts two inputs");
        next[a->second].push_back(b->second);
    }
    std::vector<std::size_t> result;
    for (std::size_t i = 0; i < nodes.size(); ++i)
        if (!degree[i]) result.push_back(i);
    for (std::size_t i = 0; i < result.size(); ++i)
        for (std::size_t child : next[result[i]])
            if (!--degree[child]) result.push_back(child);
    if (result.size() != nodes.size()) return fail("Cable creates a cycle");
    if (order) *order = std::move(result);
    if (error) error->clear();
    return true;
}

bool Graph::connect(std::uint64_t from, std::uint64_t to, std::string *error, int port)
{
    if (port < 0) {
        port = 0;
        while (std::any_of(edges.begin(), edges.end(), [&](const Edge &e) { return e.to == to && e.port == port; })) ++port;
    }
    edges.push_back({from, to, port});
    if (compile(nullptr, error)) return true;
    edges.pop_back();
    return false;
}

// ---------------------------------------------------------------------------
// The run
// ---------------------------------------------------------------------------
bool GraphProcessor::configure(const Graph &graph, std::string *error)
{
    std::vector<std::size_t> order;
    if (!graph.compile(&order, error)) return false;
    // Preserve unaffected signal histories across edits; rewiring or changing a source resets its descendants. Layout is kept outside
    // this signature.
    std::map<std::uint64_t, std::size_t> index;
    std::vector<std::vector<std::size_t>> inputs(graph.nodes.size());
    for (std::size_t i = 0; i < graph.nodes.size(); ++i) index.emplace(graph.nodes[i].id, i);
    for (const Graph::Edge &edge : graph.edges) {
        auto &ports = inputs[index.at(edge.to)];
        ports.resize(std::max(ports.size(), std::size_t(edge.port) + 1), kMissing);
        ports[std::size_t(edge.port)] = index.at(edge.from);
    }
    std::vector<Processor> processors(graph.nodes.size());
    std::vector<std::optional<double>> values(graph.nodes.size());
    std::vector<bool> kept(graph.nodes.size());
    // What a source is bound to: its settings without its name and id
    const auto binding = [](const Interaction &settings) {
        Interaction s = settings;
        s.name.clear();
        s.id = 0;
        return toJson(s);
    };
    for (std::size_t i : order) {
        const Graph::Node &node = graph.nodes[i];
        const auto old = m_index.find(node.id);
        if (old == m_index.end()) continue;
        const std::size_t j = old->second;
        const Graph::Node &before = m_graph.nodes[j];
        bool same = node.kind == before.kind && inputs[i].size() == m_inputs[j].size();
        if (node.kind == Graph::Kind::Source)
            same = same && node.mapping == before.mapping && binding(node.settings) == binding(before.settings);
        for (std::size_t k = 0; same && k < inputs[i].size(); ++k)
            same = inputs[i][k] == kMissing || m_inputs[j][k] == kMissing
                       ? inputs[i][k] == m_inputs[j][k]
                       : kept[inputs[i][k]] && graph.nodes[inputs[i][k]].id == m_graph.nodes[m_inputs[j][k]].id;
        if (!same) continue;
        kept[i] = true;
        processors[i] = m_processors[j];
        values[i] = m_values[j];
    }
    m_graph = graph;
    m_order = std::move(order);
    m_index = std::move(index);
    m_inputs = std::move(inputs);
    m_values = std::move(values);
    m_processors = std::move(processors);
    m_eventDirty.assign(graph.nodes.size(), false);
    return true;
}

void GraphProcessor::input(std::uint64_t id, double v)
{
    const auto at = m_index.find(id);
    if (at != m_index.end() && m_graph.nodes[at->second].kind == Graph::Kind::Source && std::isfinite(v)) {
        m_values[at->second] = v;
        m_eventDirty[at->second] = true;
    }
}

void GraphProcessor::clearInput(std::uint64_t id)
{
    const auto at = m_index.find(id);
    if (at != m_index.end()) m_values[at->second].reset();
}

double GraphProcessor::hit(std::uint64_t id, const OnsetFlux &flux, double dt)
{
    const auto at = m_index.find(id);
    if (at == m_index.end()) return 0;
    return m_processors[at->second].hit(flux, m_graph.nodes[at->second].settings, dt);
}

void GraphProcessor::step(double dt, bool eventOnly)
{
    using Kind = Graph::Kind;
    for (std::size_t i : m_order) {
        const Graph::Node &node = m_graph.nodes[i];
        if (node.kind == Kind::Source) {
            if (!node.settings.enabled) m_values[i].reset();
            continue;
        }
        bool fresh = false;
        for (std::size_t parent : m_inputs[i])
            if (parent != kMissing) fresh = fresh || m_eventDirty[parent];
        m_eventDirty[i] = fresh;
        if (eventOnly && !fresh) continue;
        if (eventOnly && node.kind == Kind::Filter) {
            const bool timed = std::any_of(node.settings.filters.begin(), node.settings.filters.end(), [](const Stage &f) {
                return f.enabled && f.kind != filter::Kind::Toggle && f.kind != filter::Kind::Curve && f.kind != filter::Kind::Math &&
                       f.kind != filter::Kind::Clamp && f.kind != filter::Kind::Steps && f.kind != filter::Kind::Threshold;
            });
            if (timed) {
                m_eventDirty[i] = false;
                continue;
            }
        }
        std::optional<double> value;
        if (node.kind == Kind::Mix || node.kind == Kind::Select) {
            const auto inputAt = [&](std::size_t port) -> std::optional<double> {
                return port >= m_inputs[i].size() || m_inputs[i][port] == kMissing ? std::nullopt : m_values[m_inputs[i][port]];
            };
            if (node.kind == Kind::Select) value = inputAt(node.selectedInput == 0 ? 0 : 1);
            else {
                const auto a = inputAt(0), b = inputAt(1);
                const double mix = std::clamp(node.mix, 0.0, 1.0);
                if (a && b) value = *a * (1 - mix) + *b * mix;
            }
            m_values[i] = value && std::isfinite(*value) ? value : std::nullopt;
            continue;
        }
        for (std::size_t parent : m_inputs[i]) {
            if (parent == kMissing || !m_values[parent]) continue;
            if (!value) value = m_values[parent];
            else if (node.kind == Kind::Add) *value += *m_values[parent];
            else if (node.kind == Kind::Maximum) *value = std::max(*value, *m_values[parent]);
            else if (node.kind == Kind::Minimum) *value = std::min(*value, *m_values[parent]);
            else if (node.kind == Kind::Multiply) *value *= *m_values[parent];
        }
        if ((node.kind == Kind::Filter || node.kind == Kind::Destination) && node.settings.enabled && value) {
            m_processors[i].input(node.settings, *value);
            value = m_processors[i].step(node.settings, dt);
        }
        m_values[i] = value && std::isfinite(*value) ? value : std::nullopt;
    }
}

bool GraphProcessor::eventOutput(std::uint64_t id) const
{
    const auto at = m_index.find(id);
    return at != m_index.end() && m_eventDirty[at->second];
}

void GraphProcessor::clearEvent() { std::fill(m_eventDirty.begin(), m_eventDirty.end(), false); }

std::optional<double> GraphProcessor::value(std::uint64_t id) const
{
    const auto at = m_index.find(id);
    return at == m_index.end() ? std::nullopt : m_values[at->second];
}

std::set<std::uint64_t> referencedHolders(const Graph &graph)
{
    std::vector<Interaction> inside;
    inside.reserve(graph.nodes.size());
    for (const Graph::Node &node : graph.nodes) inside.push_back(node.settings);
    return referencedHolders(inside);
}

} // namespace pxs::core::interaction
