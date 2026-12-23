#include <pxs/core/net/dmx_sender.h>

#include <pxs/core/net/discovery.h>

#include <algorithm>
#include <random>

namespace pxs::core::net {

namespace {

constexpr int kTerminations = 3;
constexpr std::int64_t kPriorityMs = 1000;
constexpr int kSacnTtl = 4;

// The levels of an output in a map keyed by (output, universe): its first entry
template <class Map> auto firstOf(Map &map, std::uint64_t output)
{
    return map.lower_bound({output, 0});
}

} // namespace

struct DmxSender::Link {
    explicit Link(Loop &loop) : socket(loop) {}
    dmx::Output settings;
    UdpSocket socket;
    std::vector<Address> to;             // none: sACN's group, by universe
    std::map<int, std::uint8_t> streams; // the universes on their way (application's numbering) and their sequence
    int timer = 0;
    std::uint64_t ownedRevision = 0;
    std::int64_t nextPriority = 0;
    std::uint64_t packets = 0;
    std::string error;
};

DmxSender::DmxSender(Loop &loop) : m_loop(loop)
{
    std::random_device random;
    for (auto &byte : m_cid) byte = std::uint8_t(random());
    m_cid[6] = std::uint8_t((m_cid[6] & 0x0f) | 0x40); // a random UUID (RFC 4122, version 4)
    m_cid[8] = std::uint8_t((m_cid[8] & 0x3f) | 0x80);
}

DmxSender::~DmxSender()
{
    stop();
}

void DmxSender::setOutputs(const std::vector<dmx::Output> &outputs)
{
    for (auto it = m_links.begin(); it != m_links.end();) {
        const auto same = std::find_if(outputs.begin(), outputs.end(), [&](const dmx::Output &o) { return o.id == it->first; });
        if (same != outputs.end() && same->enabled && *same == it->second->settings && it->second->socket.isOpen()) {
            ++it;
            continue;
        }
        close(*it->second);
        it = m_links.erase(it);
    }
    for (const auto &o : outputs)
        if (o.enabled && !m_links.count(o.id)) open(o);
}

void DmxSender::open(const dmx::Output &o)
{
    Link &link = *m_links.emplace(o.id, std::make_unique<Link>(m_loop)).first->second;
    link.settings = o;
    link.error = o.validate();
    if (!link.error.empty()) return;
    const bool artNetGroup = o.delivery == dmx::Delivery::Group && !o.sacn();
    if (!link.socket.open({.interfaceAddress = o.interfaceAddress, .ipv6 = false, .broadcast = artNetGroup, .multicastTtl = kSacnTtl}, &link.error))
        return;
    const auto port = std::uint16_t(o.effectivePort());
    if (o.delivery == dmx::Delivery::Unicast)
        for (const auto &d : o.destinations) Address::parse(d, port, link.to.emplace_back());
    else if (artNetGroup) link.to.push_back({broadcastAddress(link.socket.local().ip), port});
    link.timer = m_loop.atRate(o.rate, [this, &link] { tick(link); });
}

void DmxSender::close(Link &link)
{
    m_loop.cancel(link.timer);
    link.timer = 0;
    while (!link.streams.empty()) terminate(link, link.streams.begin()->first);
}

void DmxSender::terminate(Link &link, int universe)
{
    if (link.settings.sacn())
        for (int i = 0; i < kTerminations; ++i) send(link, universe, {}, 0, true);
    link.streams.erase(universe);
}

bool DmxSender::send(Link &link, int universe, const dmx::Bytes &values, std::uint8_t startCode, bool terminated)
{
    const dmx::Output &o = link.settings;
    const auto wire = o.wireUniverse(universe);
    if (!wire) {
        link.error = "Universe " + std::to_string(universe) + " is outside the protocol's range";
        return false;
    }
    std::uint8_t &sequence = link.streams[universe];
    sequence = o.sacn() ? std::uint8_t(sequence + 1) : std::uint8_t(sequence % 255 + 1); // Art-Net's 1..255: 0 says "not used"
    dmx::Frame f;
    f.sacn = o.sacn();
    f.universe = *wire;
    f.priority = o.priority;
    f.sequence = sequence;
    f.cid.assign(m_cid.begin(), m_cid.end());
    f.values = values;
    f.startCode = startCode;
    f.name = o.sourceName;
    f.terminated = terminated;
    if (o.transmission == dmx::Transmission::Partial && !startCode && !terminated)
        f.length = int(std::min(values.size(), std::size_t(dmx::kChannelCount))); // encode() holds it to what the protocol takes
    const auto packet = dmx::encode(f);
    if (packet.empty()) {
        link.error = "Universe " + std::to_string(universe) + " cannot be encoded";
        return false;
    }
    bool sent = true;
    if (link.to.empty()) {
        Address group;
        Address::parse(dmx::sacnGroup(*wire), std::uint16_t(o.effectivePort()), group);
        sent = link.socket.send(packet, group, &link.error);
    }
    for (const Address &a : link.to) sent = link.socket.send(packet, a, &link.error) && sent;
    if (sent) ++link.packets;
    return sent;
}

void DmxSender::tick(Link &link)
{
    const std::uint64_t id = link.settings.id;
    link.error.clear();
    for (auto it = link.streams.begin(); it != link.streams.end();) { // a universe that is no longer given ends
        const int universe = it++->first;
        if (!m_levels.count({id, universe})) terminate(link, universe);
    }
    for (auto it = firstOf(m_levels, id); it != m_levels.end() && it->first.first == id; ++it)
        send(link, it->first.second, it->second, 0, false);

    if (!link.settings.sacn()) return;
    const auto now = Loop::nowMs();
    if (link.ownedRevision == m_ownedRevision && now < link.nextPriority) return;
    link.ownedRevision = m_ownedRevision;
    link.nextPriority = now + kPriorityMs;
    for (auto it = firstOf(m_owned, id); it != m_owned.end() && it->first.first == id; ++it) {
        if (!m_levels.count(it->first)) continue;
        dmx::Bytes priorities(std::size_t(dmx::kChannelCount), 0);
        for (std::size_t c = 0; c < std::min(priorities.size(), it->second.size()); ++c)
            if (it->second[c]) priorities[c] = std::uint8_t(std::clamp(link.settings.priority, 1, 200));
        send(link, it->first.second, priorities, 0xDD, false);
    }
}

void DmxSender::submit(dmx::Universes levels, dmx::Universes owned)
{
    m_levels = std::move(levels);
    if (owned == m_owned) return;
    m_owned = std::move(owned);
    ++m_ownedRevision;
}

void DmxSender::stop()
{
    for (auto &[id, link] : m_links) close(*link);
    m_links.clear();
}

DmxSender::State DmxSender::state(std::uint64_t output) const
{
    const auto it = m_links.find(output);
    if (it == m_links.end()) return {};
    const Link &l = *it->second;
    return {l.error.empty() ? State::Level::Ok : State::Level::Error, l.error, l.packets, l.socket.local()};
}

bool DmxSender::owns(const dmx::Frame &frame, const Address &from) const
{
    if (frame.sacn) return std::equal(frame.cid.begin(), frame.cid.end(), m_cid.begin(), m_cid.end());
    return std::any_of(m_links.begin(), m_links.end(), [&](const auto &entry) {
        const Address local = entry.second->socket.local();
        if (!local.port || local.port != from.port) return false;
        if (local.ip) return local.ip == from.ip;
        const auto mine = localAddresses(); // sent from every card: the address is one of this machine's
        return from.ip >> 24 == 127 || std::find(mine.begin(), mine.end(), from.ip) != mine.end();
    });
}

} // namespace pxs::core::net
