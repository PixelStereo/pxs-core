// What a project knows of its devices and the endpoints they are patched on.
#include <pxs/core/device/device.h>

#include <algorithm>
#include <map>
#include <tuple>

namespace pxs::core::device {

std::uint64_t Registry::idFor(const std::string &key)
{
    const auto it = m_ids.find(key);
    if (it != m_ids.end()) {
        const std::uint64_t id = it->second;
        const bool held = m_devices.count(id) || m_endpoints.count(id);
        const bool sameKey = (m_devices.count(id) && m_devices.at(id).key() == key) || (m_endpoints.count(id) && m_endpoints.at(id).key() == key);
        if (!held || sameKey) return id;
        m_ids.erase(it); // its id is another device's now: a new one
    }
    for (bool used = true; used;) {
        used = m_devices.count(m_next) > 0 || m_endpoints.count(m_next) > 0;
        for (const auto &[k, id] : m_ids) used = used || id == m_next;
        if (used) ++m_next;
    }
    m_ids[key] = m_next;
    return m_next++;
}

namespace {

// Keeps the key of an id: a renamed (or moved) thing leaves its old key, which a new one may take
void rekey(std::map<std::string, std::uint64_t> &ids, std::uint64_t id, const std::string &key)
{
    for (auto it = ids.begin(); it != ids.end();) it = it->second == id && it->first != key ? ids.erase(it) : std::next(it);
    ids[key] = id;
}

} // namespace

std::uint64_t Registry::put(Device d)
{
    if (d.id == 0) d.id = idFor(d.key());
    else {
        rekey(m_ids, d.id, d.key());
        m_next = std::max(m_next, d.id + 1);
    }
    const std::uint64_t id = d.id;
    m_devices[id] = std::move(d);
    return id;
}

std::uint64_t Registry::put(Endpoint e)
{
    if (e.id == 0) e.id = idFor(e.key());
    else {
        rekey(m_ids, e.id, e.key());
        m_next = std::max(m_next, e.id + 1);
    }
    const std::uint64_t id = e.id;
    m_endpoints[id] = std::move(e);
    return id;
}

bool Registry::remove(std::uint64_t id)
{
    forgetSent(id);
    if (m_endpoints.erase(id) > 0) return true;
    return m_devices.erase(id) > 0;
}

Device *Registry::findDevice(std::uint64_t id)
{
    const auto it = m_devices.find(id);
    return it == m_devices.end() ? nullptr : &it->second;
}

const Device *Registry::findDevice(std::uint64_t id) const
{
    const auto it = m_devices.find(id);
    return it == m_devices.end() ? nullptr : &it->second;
}

Endpoint *Registry::findEndpoint(std::uint64_t id)
{
    const auto it = m_endpoints.find(id);
    return it == m_endpoints.end() ? nullptr : &it->second;
}

const Endpoint *Registry::findEndpoint(std::uint64_t id) const
{
    const auto it = m_endpoints.find(id);
    return it == m_endpoints.end() ? nullptr : &it->second;
}

std::vector<const Device *> Registry::devices() const
{
    std::vector<const Device *> out;
    for (const auto &[id, d] : m_devices) out.push_back(&d);
    std::stable_sort(out.begin(), out.end(), [](const Device *a, const Device *b) { return std::tie(a->kind, a->name) < std::tie(b->kind, b->name); });
    return out;
}

std::vector<const Endpoint *> Registry::endpoints() const
{
    std::vector<const Endpoint *> out;
    for (const auto &[id, e] : m_endpoints) out.push_back(&e);
    std::stable_sort(out.begin(), out.end(), [](const Endpoint *a, const Endpoint *b) {
        return std::tie(a->kind, a->name) < std::tie(b->kind, b->name);
    });
    return out;
}

std::vector<DmxOverlap> Registry::dmxOverlaps() const
{
    // The device that holds each channel of each (output, universe), and the overlaps found
    std::map<std::tuple<std::uint64_t, int, int>, std::uint64_t> held;
    std::vector<DmxOverlap> out;
    for (const auto &[id, d] : m_devices) {
        if (d.kind != Kind::Dmx) continue;
        for (const Patch &p : d.patches) {
            if (p.direction != Direction::Out) continue; // an input reads its circuits, it does not write them
            for (const Address &a : d.addresses) {
                const auto [first, width] = dmxChannels(d, p, a);
                for (int c = first; c && c < first + width; ++c) {
                    const auto slot = std::make_tuple(p.endpoint, p.universe, c);
                    const auto it = held.find(slot);
                    if (it == held.end()) {
                        held[slot] = id;
                    } else if (it->second != id) {
                        out.push_back({p.endpoint, p.universe, c, it->second, id});
                    }
                }
            }
        }
    }
    return out;
}

std::string Registry::patchProblem(const Device &d) const
{
    for (const Patch &p : d.patches) {
        const Endpoint *e = findEndpoint(p.endpoint);
        if (!e) continue; // not there yet: the device is offline until it is
        if (!allowed(d.kind, e->kind, p.direction))
            return std::string(name(d.kind)) + " cannot be patched on " + name(e->kind) + (p.direction == Direction::In ? " in" : " out");
        if (d.kind == Kind::Dmx && (p.universe < 1 || p.universe > kMaxUniverse)) return "The universe is not within 1 to " + std::to_string(kMaxUniverse);
        if (d.kind == Kind::Dmx && (p.start < 1 || p.start > kChannelCount)) return "The start address is not within 1 to 512";
        if (e->kind == Kind::Audio && p.channel < 1) return "The audio channel is not 1 or more";
    }
    return {};
}

bool Registry::changed(std::uint64_t id, const std::string &path, double value)
{
    const auto k = std::make_pair(id, path);
    const auto it = m_last.find(k);
    if (it != m_last.end() && it->second == value) return false;
    m_last[k] = value;
    return true;
}

std::optional<double> Registry::last(std::uint64_t id, const std::string &path) const
{
    const auto it = m_last.find({id, path});
    if (it == m_last.end()) return std::nullopt;
    return it->second;
}

void Registry::forgetSent(std::uint64_t id)
{
    for (auto it = m_last.begin(); it != m_last.end();) it = it->first.first == id ? m_last.erase(it) : std::next(it);
}
} // namespace pxs::core::device
