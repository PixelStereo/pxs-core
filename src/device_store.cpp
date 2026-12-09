#include <pxs/core/device/store.h>

#include <algorithm>

namespace pxs::core::device {

std::uint64_t RegistryStore::addEndpoint(Endpoint endpoint)
{
    endpoint.id = 0;
    endpoint.manual = true;
    // The same point of the transport is the same endpoint: its key is its identity
    for (const Endpoint *e : m_registry.endpoints())
        if (e->key() == endpoint.key()) return e->id;
    if (endpoint.kind == Kind::OscQuery || endpoint.kind == Kind::Dmx || endpoint.kind == Kind::Timecode) return 0;
    if (endpoint.name.empty()) endpoint.name = name(endpoint.kind);
    if (!endpoint.validate().empty()) return 0;
    return m_registry.put(endpoint);
}

bool RegistryStore::setEndpoint(const Endpoint &endpoint)
{
    const Endpoint *was = m_registry.findEndpoint(endpoint.id);
    if (!was || !was->manual || was->kind != endpoint.kind) return false;
    Endpoint e = endpoint;
    e.manual = true;
    if (!e.validate().empty()) return false;
    m_registry.put(e);
    return true;
}

void RegistryStore::removeEndpoint(std::uint64_t id)
{
    const Endpoint *e = m_registry.findEndpoint(id);
    if (!e || !e->manual) return;
    for (const Device *d : m_registry.devices()) {
        const auto on = [id](const Patch &p) { return p.endpoint == id; };
        if (std::none_of(d->patches.begin(), d->patches.end(), on)) continue;
        Device without = *d;
        without.patches.erase(std::remove_if(without.patches.begin(), without.patches.end(), on), without.patches.end());
        m_registry.put(without);
    }
    m_registry.remove(id);
}

bool RegistryStore::setDevice(const Device &device)
{
    const Device *was = m_registry.findDevice(device.id);
    if (!was || !was->manual || was->kind != device.kind || !m_registry.patchProblem(device).empty()) return false;
    Device d = device;
    d.manual = true;
    m_registry.put(d);
    m_registry.forgetSent(d.id);
    return true;
}

void RegistryStore::removeDevice(std::uint64_t id)
{
    const Device *d = m_registry.findDevice(id);
    if (!d || !d->manual) return;
    m_registry.remove(id);
}

} // namespace pxs::core::device
