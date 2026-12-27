#include <pxs/core/device/dmx_board.h>

#include <algorithm>
#include <cmath>
#include <set>

namespace pxs::core::device {

void DmxBoard::setOutputs(std::vector<dmx::Output> outputs, const Registry &registry)
{
    std::uint64_t next = nextOutputId(registry);
    for (const auto &o : outputs) next = std::max(next, o.id + 1);
    std::set<std::uint64_t> ids;
    m_endpoints.clear();
    for (auto &o : outputs) {
        if (!o.id || ids.count(o.id)) o.id = next++;
        ids.insert(o.id);
        m_highest = std::max(m_highest, o.id);
        o.rate = std::clamp(std::isfinite(o.rate) ? o.rate : dmx::Output{}.rate, 1.0, o.maxRate());
        o.priority = std::clamp(o.priority, 0, 200);
        o.port = std::clamp(o.port, 0, 65535);
        Endpoint e;
        e.id = dmxEndpointOf(o.id);
        e.kind = Kind::Dmx;
        e.manual = false; // saved with the outputs, not as an endpoint of its own
        e.name = o.name.empty() ? "DMX output" : o.name;
        m_endpoints[e.id] = e;
    }
    m_outputs = std::move(outputs);
    configure(registry);
}

std::uint64_t DmxBoard::nextOutputId(const Registry &registry) const
{
    std::uint64_t highest = m_highest;
    for (const Device *d : registry.devices())
        for (const Patch &p : d->patches) highest = std::max(highest, outputOf(p.endpoint));
    return highest + 1;
}

std::string DmxBoard::patchProblem(const Device &device) const
{
    if (device.kind != Kind::Dmx) return {};
    for (const Patch &p : device.patches)
        for (const auto &o : m_outputs)
            if (dmxEndpointOf(o.id) == p.endpoint)
                if (auto why = o.universeProblem(p.universe); !why.empty()) return why;
    return {};
}

void DmxBoard::configure(const Registry &registry)
{
    std::set<std::uint64_t> endpoints;
    for (const auto &entry : m_endpoints) endpoints.insert(entry.first);
    m_levels.configure(registry, endpoints);
    m_stale = true;
}

bool DmxBoard::send(std::uint64_t device, const std::string &path, double value)
{
    if (!m_levels.send(device, path, value)) return false;
    m_stale = true;
    return true;
}

void DmxBoard::clearLevels()
{
    m_levels.clearLevels();
    m_stale = true;
}

std::optional<int> DmxBoard::level(const Registry &registry, std::uint64_t id, const std::string &path)
{
    const Device *device = registry.findDevice(id);
    if (!device || device->kind != Kind::Dmx) return std::nullopt;
    const auto out = std::find_if(device->patches.begin(), device->patches.end(), [this](const Patch &p) {
        return p.direction == Direction::Out && m_endpoints.count(p.endpoint) > 0;
    });
    const Address *address = m_levels.address(id, path);
    if (out == device->patches.end() || !address) return std::nullopt;
    const auto channels = dmxChannels(*device, *out, *address);
    const auto &all = universes();
    const auto universe = all.find({outputOf(out->endpoint), out->universe});
    if (!channels.first || universe == all.end()) return std::nullopt;
    const auto first = std::size_t(channels.first - 1);
    if (universe->second.size() < first + std::size_t(channels.second)) return std::nullopt;
    const int coarse = universe->second[first];
    return channels.second == 2 ? coarse * 256 + universe->second[first + 1] : coarse;
}

const dmx::Universes &DmxBoard::universes()
{
    if (!m_stale) return m_universes;
    m_stale = false;
    dmx::Universes next;
    for (const auto &[key, frame] : m_levels.render()) next[{outputOf(key.first), key.second}].assign(frame.begin(), frame.end());
    if (next != m_universes) {
        m_universes = std::move(next);
        m_changed = true;
    }
    return m_universes;
}

bool DmxBoard::takeChanged()
{
    universes();
    return std::exchange(m_changed, false);
}

} // namespace pxs::core::device
