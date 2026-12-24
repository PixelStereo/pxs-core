#include <pxs/core/device/patching.h>

#include <algorithm>
#include <set>

namespace pxs::core::device::patching {

namespace {

std::string trimmed(const std::string &s)
{
    const auto space = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    auto first = std::find_if_not(s.begin(), s.end(), space);
    auto last = std::find_if_not(s.rbegin(), std::string::const_reverse_iterator(first), space).base();
    return std::string(first, last);
}

bool has(const std::vector<Patch> &patches, const Patch &p) { return std::find(patches.begin(), patches.end(), p) != patches.end(); }

bool isOn(const Device &d, std::uint64_t endpoint)
{
    return std::any_of(d.patches.begin(), d.patches.end(), [&](const Patch &p) { return p.endpoint == endpoint; });
}

} // namespace

Endpoint osc(const std::string &host, int port)
{
    Endpoint e;
    e.kind = Kind::Osc;
    e.host = trimmed(host);
    e.port = port >= 1 && port <= 65535 ? static_cast<std::uint16_t>(port) : 0; // past a port: none, which validate() refuses (it wrapped)
    e.name = e.host + ":" + std::to_string(e.port);
    return e;
}

Endpoint oscListen(int port) { return osc("0.0.0.0", port); }

Endpoint midi(const std::string &portName)
{
    Endpoint e;
    e.kind = Kind::Midi;
    e.midiPort = portName;
    e.name = portName.empty() ? std::string("MIDI") : portName;
    return e;
}

Endpoint virtualMidi(const std::string &name)
{
    Endpoint e;
    e.kind = Kind::Midi;
    e.midiPort = kVirtualMidiPort;
    e.name = name;
    return e;
}

Endpoint audio(const std::string &device)
{
    Endpoint e;
    e.kind = Kind::Audio;
    e.audioDevice = device;
    e.name = device == "@default" ? std::string("Audio") : device;
    return e;
}

std::uint64_t find(const Directory &directory, const Endpoint &like)
{
    const std::string key = like.key();
    for (const Endpoint *e : directory.endpoints())
        if (e->kind == like.kind && e->key() == key) return e->id;
    return 0;
}

std::uint64_t obtain(Store &store, const Endpoint &like)
{
    if (const std::uint64_t id = find(store, like)) return id;
    return store.addEndpoint(like);
}

std::vector<const Device *> users(const Directory &directory, std::uint64_t endpoint)
{
    std::vector<const Device *> out;
    for (const Device *d : directory.devices())
        if (std::any_of(d->patches.begin(), d->patches.end(), [endpoint](const Patch &p) { return p.endpoint == endpoint; })) out.push_back(d);
    return out;
}

void prune(Store &store, std::uint64_t endpoint)
{
    const Endpoint *e = store.endpoint(endpoint);
    if (!e || !e->manual || e->kind == Kind::Audio || !users(store, endpoint).empty()) return;
    store.removeEndpoint(endpoint);
}

bool connect(Store &store, std::uint64_t device, const Endpoint &to, Direction direction, int channel)
{
    if (!store.device(device)) return false;
    const bool existed = find(store, to) != 0;
    const std::uint64_t eid = obtain(store, to);
    if (!eid) return false;
    Device copy = *store.device(device);
    Patch patch;
    patch.endpoint = eid;
    patch.direction = direction;
    patch.channel = channel;
    if (has(copy.patches, patch)) return true;
    copy.patches.push_back(patch);
    if (store.setDevice(copy)) return true;
    if (!existed) store.removeEndpoint(eid);
    return false;
}

bool relink(Store &store, std::uint64_t device, const Patch &fromRef, const Endpoint &to)
{
    const Patch from = fromRef; // the caller may hold the patch of the device itself, which changes under it
    const Device *d = store.device(device);
    if (!d || !has(d->patches, from)) return false;
    const bool existed = find(store, to) != 0;
    const std::uint64_t eid = obtain(store, to);
    if (!eid) return false;
    if (eid == from.endpoint) return true;
    Device copy = *store.device(device);
    Patch moved = from;
    moved.endpoint = eid;
    const auto at = std::find(copy.patches.begin(), copy.patches.end(), from);
    if (has(copy.patches, moved)) copy.patches.erase(at); // already there
    else *at = moved;
    if (!store.setDevice(copy)) {
        if (!existed) store.removeEndpoint(eid);
        return false;
    }
    prune(store, from.endpoint);
    return true;
}

bool disconnect(Store &store, std::uint64_t device, const Patch &patchRef)
{
    const Patch patch = patchRef; // as in relink
    const Device *d = store.device(device);
    if (!d) return false;
    Device copy = *d;
    const auto at = std::find(copy.patches.begin(), copy.patches.end(), patch);
    if (at == copy.patches.end()) return false;
    copy.patches.erase(at);
    if (!store.setDevice(copy)) return false;
    prune(store, patch.endpoint);
    return true;
}

void moveAll(Store &store, std::uint64_t from, std::uint64_t to, std::optional<Direction> only, std::uint64_t except)
{
    if (from == to || !store.endpoint(from) || !store.endpoint(to)) return;
    std::vector<std::uint64_t> ids;
    for (const Device *d : users(store, from))
        if (d->id != except) ids.push_back(d->id);
    for (const std::uint64_t id : ids) {
        Device copy = *store.device(id);
        std::vector<Patch> patches;
        for (Patch p : copy.patches) {
            if (p.endpoint == from && (!only || p.direction == *only)) p.endpoint = to;
            if (!has(patches, p)) patches.push_back(p);
        }
        copy.patches = patches;
        store.setDevice(copy);
    }
    prune(store, from);
}

void removeDevice(Store &store, std::uint64_t device)
{
    const Device *d = store.device(device);
    if (!d || !d->manual) return;
    std::set<std::uint64_t> used;
    for (const Patch &p : d->patches) used.insert(p.endpoint);
    store.removeDevice(device);
    for (const std::uint64_t eid : used) prune(store, eid);
}

std::uint64_t retargetAudio(Store &store, std::uint64_t endpoint, const std::string &device)
{
    const Endpoint *e = store.endpoint(endpoint);
    if (!e || e->kind != Kind::Audio) return 0;
    const std::uint64_t other = find(store, audio(device));
    if (other == endpoint) return endpoint;
    if (other) {
        moveAll(store, endpoint, other);
        store.removeEndpoint(endpoint);
        return other;
    }
    Endpoint copy = *e;
    if (copy.name == audio(copy.audioDevice).name) copy.name = audio(device).name; // a name nobody typed follows the device
    copy.audioDevice = device;
    store.setEndpoint(copy);
    return endpoint;
}

int freeOscPort(const Directory &directory, Direction direction)
{
    std::set<int> taken;
    for (const Endpoint *e : directory.endpoints())
        if (e->kind == Kind::Osc) taken.insert(e->port);
    int port = direction == Direction::In ? 8001 : 9001;
    while (taken.count(port) && port < 65535) ++port;
    return port;
}

Announced announced(Registry &registry, const std::string &name, const std::string &host, std::uint16_t port)
{
    for (const Endpoint *e : registry.endpoints()) {
        if (e->kind != Kind::OscQuery || e->manual || e->name != name) continue;
        const std::uint64_t id = e->id;
        const bool moved = e->host != host || e->port != port;
        if (moved) {
            Endpoint there = *e;
            there.host = host;
            there.port = port;
            registry.put(std::move(there));
        }
        return {id, false, moved};
    }
    Endpoint e;
    e.kind = Kind::OscQuery;
    e.manual = false;
    e.name = name;
    e.host = host;
    e.port = port;
    const std::uint64_t id = registry.put(std::move(e));
    Device d;
    d.kind = Kind::OscQuery;
    d.manual = false;
    d.name = name;
    d.patches = {Patch{id, Direction::Out, 1, 1, 1}};
    registry.put(std::move(d));
    return {id, true, false};
}

bool nameByServer(Registry &registry, std::uint64_t endpoint, const std::string &name)
{
    if (name.empty()) return false;
    for (const Device *d : registry.devices()) {
        if (d->kind != Kind::OscQuery || !d->manual || d->name == name || !isOn(*d, endpoint)) continue;
        Device named = *d;
        named.name = name;
        registry.put(std::move(named));
        return true;
    }
    return false;
}

std::string freeMidiPort(const Directory &directory, const std::vector<std::string> &machine)
{
    for (const std::string &name : machine)
        if (!find(directory, midi(name))) return name;
    return machine.empty() ? std::string() : machine.front();
}

} // namespace pxs::core::device::patching
