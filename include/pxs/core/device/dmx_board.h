#pragma once
// The DMX side of the devices: the application's outputs, each an endpoint to patch fixtures on, the levels of the circuits, and the universes
// they make, ready for net::DmxThread. What came with a change is asked for (takeChanged): it calls nobody.
#include <pxs/core/device/device.h>
#include <pxs/core/device/dmx_state.h>
#include <pxs/core/dmx/output.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pxs::core::device {

// The endpoint of an output: a range of its own, so that it never takes the id of a device
inline constexpr std::uint64_t kDmxEndpointBase = std::uint64_t(1) << 32;
constexpr std::uint64_t dmxEndpointOf(std::uint64_t output) { return kDmxEndpointBase + output; }
constexpr std::uint64_t outputOf(std::uint64_t endpoint) { return endpoint >= kDmxEndpointBase ? endpoint - kDmxEndpointBase : 0; }

class DmxBoard
{
public:
    // The outputs from now on. An id missing or given twice is made, the rate, the priority and the port are brought into their ranges
    void setOutputs(std::vector<dmx::Output> outputs, const Registry &registry);
    const std::vector<dmx::Output> &outputs() const { return m_outputs; }
    const std::map<std::uint64_t, Endpoint> &endpoints() const { return m_endpoints; } // by dmxEndpointOf
    // An id for a new output: past every one there has been, and every one a patch still names (a fixture whose output was deleted stays
    // patched on it). The id of a deleted output is not given to another
    std::uint64_t nextOutputId(const Registry &registry) const;

    // Why a fixture's patches cannot be used on these outputs (a universe that the protocol of its output does not have), or empty. One on an
    // output that is not there is not a problem. Registry::patchProblem says the rest
    std::string patchProblem(const Device &device) const;

    void configure(const Registry &registry); // the fixtures changed
    bool send(std::uint64_t device, const std::string &path, double value); // false: no such circuit
    std::optional<double> value(std::uint64_t device, const std::string &path) const { return m_levels.value(device, path); } // sent; none: never
    void clearLevels(); // every circuit back to zero
    // The level of a circuit (8 or 16 bits) as its universe has it, on the first output there that the fixture is patched on; none: it has none
    std::optional<int> level(const Registry &registry, std::uint64_t device, const std::string &path);

    // By output and universe, computed when something changed: 512 bytes each
    const dmx::Universes &universes();
    bool takeChanged(); // universes() changed since this was last asked

private:
    std::vector<dmx::Output> m_outputs;
    std::map<std::uint64_t, Endpoint> m_endpoints;
    std::uint64_t m_highest = 0;
    DmxState m_levels;
    dmx::Universes m_universes;
    bool m_stale = false, m_changed = false;
};

} // namespace pxs::core::device
