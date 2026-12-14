#pragma once
// The filters of a tile run: the interaction filters (Average, Damper, Curve, Clamp, Steps, Delay, Hold…) put on what a slider or a switch
// sends. The chain works on the tile's range as 0..1: what the operator sets is brought to 0..1, goes through the stages in their order,
// and the result is given back in the tile's range. A stage that moves by itself (Average, Damper, Delay, Hold…) goes on after the
// operator let go: the application calls step() every frame while active(). Pure: no clock (the frames' durations are given).
#include <pxs/core/controls/control.h>
#include <pxs/core/interaction/interaction.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pxs::core::controls {

class FilterRunner {
public:
    // The operator set a value (0..1 in the tile's range). The value to send now (none: a stage holds it back for now)
    std::optional<double> input(std::uint64_t id, const std::vector<interaction::Stage> &filters, double x);
    // `dt` seconds go by: the tiles whose result moved, with it (0..1)
    std::vector<std::pair<std::uint64_t, double>> step(double dt);
    // What the stages made of the last value of a tile (none: nothing set yet)
    std::optional<FilterTrace> trace(std::uint64_t id) const;
    bool active() const; // some chain still moves by itself
    void forget(std::uint64_t id) { m_runs.erase(id); }
    void clear() { m_runs.clear(); }

private:
    struct Run {
        interaction::Interaction chain; // only its filters are used
        interaction::Processor processor;
        std::string signature;
        double last = 0, quiet = 0, patience = 2;
        bool live = false;
    };
    std::map<std::uint64_t, Run> m_runs;
};

} // namespace pxs::core::controls
