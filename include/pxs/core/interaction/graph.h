#pragma once
// The interaction graph: sources, filters and destinations wired by cables, edited off the hot path. A source fans out to as many
// destinations as it is wired to, each with filters of its own: what drives several targets from one value (a timeline's track, a
// fader) after shared filters. Only explicit combiners (Add, Maximum, Multiply, Minimum, Mix, Select) take more than one input. Stable
// node ids identify their state whatever the layout.
//
// A Source node reads its value from its settings' source (an event, Internal, Audio), or reuses a Mapping of the list (`mapping`: its
// result, or its result after its shared filters when its source path is "shared"). A Filter node runs its settings' filters; a
// Destination node runs its own and writes its settings' target. The graph is scalar: colours, points and actions are the list's.
#include <pxs/core/interaction/interaction.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::core::interaction {

struct Graph {
    enum class Kind { Source = 0, Filter, Destination, Add, Maximum, Multiply, Minimum, Mix, Select };
    struct Node {
        std::uint64_t id = 0;
        Kind kind = Kind::Source;
        Interaction settings;
        double mix = 0.5;
        int selectedInput = 0;
        double x = 0, y = 0;
        bool positioned = false;
        std::uint64_t mapping = 0; // a Mapping of the list whose result this Source reuses (0: none)
    };
    struct Edge {
        std::uint64_t from = 0, to = 0;
        int port = 0;
    };
    std::vector<Node> nodes;
    std::vector<Edge> edges;

    // The order its nodes are run in; false (and `error` says why) when it is not a valid graph: an id twice or 0, a cable to a missing
    // node, a port taken twice, a destination that sends, a cycle, several inputs where there is no combiner
    bool compile(std::vector<std::size_t> *order, std::string *error = nullptr) const;
    // A cable (port < 0: the first free one of `to`); false, and nothing changed, when the graph would not be valid
    bool connect(std::uint64_t from, std::uint64_t to, std::string *error = nullptr, int port = -1);
};

// The holders its nodes name (see the interactions')
std::set<std::uint64_t> referencedHolders(const Graph &graph);

// As a JSON object ({"version": 1, "nodes": […], "edges": […]}); nothing when it is not one, is past a limit or does not compile
std::string toJson(const Graph &graph);
std::optional<Graph> graphFromJson(std::string_view json, std::string *error = nullptr);

// The graph run: topology and storage prepared when it is configured; the sources' values given by the runner, disconnected nodes giving
// none
class GraphProcessor
{
public:
    // A new graph: the states of the nodes it did not change are kept (rewiring a node or changing a source resets what is after it)
    bool configure(const Graph &graph, std::string *error = nullptr);
    void input(std::uint64_t id, double v); // a Source's value
    void clearInput(std::uint64_t id);
    double hit(std::uint64_t id, const OnsetFlux &flux, double dt); // a Hit Source's detector
    // One frame of dt seconds; `eventOnly`: only what an event just reached, the filters that move by themselves left for the frame
    void step(double dt, bool eventOnly = false);
    bool eventOutput(std::uint64_t id) const; // an event reached it in the last step
    void clearEvent();
    std::optional<double> value(std::uint64_t id) const;

private:
    static constexpr std::size_t kMissing = std::size_t(-1);
    Graph m_graph;
    std::map<std::uint64_t, std::size_t> m_index;
    std::vector<std::size_t> m_order;
    std::vector<std::vector<std::size_t>> m_inputs;
    std::vector<std::optional<double>> m_values;
    std::vector<Processor> m_processors;
    std::vector<bool> m_eventDirty;
};

} // namespace pxs::core::interaction
