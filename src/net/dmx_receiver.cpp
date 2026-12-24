#include <pxs/core/net/dmx_receiver.h>

#include "interfaces.h"

#include <algorithm>

namespace pxs::core::net {

namespace {

constexpr int kReceiveBuffer = 1024 * 1024; // hundreds of universes come in one burst

std::string ipText(const Address &a)
{
    const std::string text = a.text();
    return text.substr(0, text.rfind(':'));
}

std::string cidText(const dmx::Bytes &cid)
{
    std::string text;
    for (const auto byte : cid) {
        text += "0123456789abcdef"[byte >> 4];
        text += "0123456789abcdef"[byte & 15];
    }
    return text;
}

bool isLoopback(std::uint32_t ip) { return ip >> 24 == 127; }

} // namespace

DmxReceiver::DmxReceiver(Loop &loop) : m_art(loop), m_artUnicast(loop), m_sacn(loop)
{
    const auto hear = [this](UdpSocket &socket, bool sacn) {
        socket.received = [this, &socket, sacn](const std::uint8_t *data, std::size_t size, const Address &from) {
            ingest(data, size, from, sacn, socket.arrivedOn());
        };
    };
    hear(m_art, false);
    hear(m_artUnicast, false);
    hear(m_sacn, true);
}

DmxReceiver::~DmxReceiver() = default;

bool DmxReceiver::open(const Options &options, std::string *error)
{
    close();
    const auto fail = [&](const std::string &why) {
        close();
        if (error) *error = why;
        return false;
    };
    Address at;
    if (!Address::parse(options.interfaceAddress, 0, at) || at.v6) return fail("The network interface is unavailable");
    m_address = at.ip;
    m_card = 0;
    const auto cards = listInterfaces(!isLoopback(at.ip) ? false : true);
    const auto card = std::find_if(cards.begin(), cards.end(), [&](const Interface &i) { return i.address == at.ip; });
    if (card != cards.end()) m_card = card->index;
    else if (!isLoopback(at.ip)) return fail("The network interface is unavailable");

    UdpSocket::Options shared;
    shared.ipv6 = false;
    shared.shared = shared.arrival = true;
    shared.receiveBuffer = kReceiveBuffer;
    std::string why;
    if (options.artNet) {
        UdpSocket::Options art = shared;
        art.port = options.artNetPort;
        // Every address, for the broadcasts; and the card's own, or another program that listens there would have what is sent to it
        if (isLoopback(at.ip)) art.interfaceAddress = options.interfaceAddress;
        if (!m_art.open(art, &why)) return fail(why);
        art.interfaceAddress = options.interfaceAddress;
        if (!isLoopback(at.ip) && !m_artUnicast.open(art, &why) && problem) problem("Local unicast listener unavailable: " + why);
    }
    if (options.sacn) {
        UdpSocket::Options sacn = shared;
        sacn.port = options.sacnPort;
        sacn.groupInterface = options.interfaceAddress;
        if (!m_sacn.open(sacn, &why)) return fail(why);
    }
    m_stats = {};
    m_sources = dmx::Sources();
    return true;
}

void DmxReceiver::close()
{
    m_art.close();
    m_artUnicast.close();
    m_sacn.close();
    m_groups.clear();
}

bool DmxReceiver::listen(const std::set<int> &universes, std::string *error)
{
    m_universes = universes;
    return follow(error);
}

bool DmxReceiver::follow(std::string *error)
{
    if (!m_sacn.isOpen()) return true;
    m_syncGroups = m_sources.syncUniverses();
    std::set<int> wanted = m_universes;
    wanted.insert(m_syncGroups.begin(), m_syncGroups.end());
    for (auto it = m_groups.begin(); it != m_groups.end();) {
        if (wanted.count(*it)) {
            ++it;
            continue;
        }
        m_sacn.leave(dmx::sacnGroup(*it));
        it = m_groups.erase(it);
    }
    bool ok = true;
    for (const int universe : wanted) {
        if (m_groups.count(universe)) continue;
        if (m_sacn.join(dmx::sacnGroup(universe), error)) m_groups.insert(universe);
        else ok = false;
    }
    return ok;
}

void DmxReceiver::prune()
{
    m_sources.prune(now());
    if (m_syncGroups != m_sources.syncUniverses()) follow(nullptr);
}

DmxReceiver::Stats DmxReceiver::stats() const
{
    Stats s = m_stats;
    s.reordered = m_sources.reordered();
    return s;
}

template <class Line> void DmxReceiver::say(const Line &line)
{
    if (const auto tell = logged) tell(line()); // a copy: who hears it may replace it
}

bool DmxReceiver::synchronize(const dmx::Sync &sync, const Address &from)
{
    const std::weak_ptr<int> alive = m_alive;
    const auto universes = m_sources.synchronize(sync, now());
    ++m_stats.received;
    say([&] {
        std::string taken;
        for (const int universe : universes) taken += (taken.empty() ? "U" : ", U") + std::to_string(universe);
        return "RX · sACN · sync U" + std::to_string(sync.universe) + " · " + ipText(from) + " · seq " + std::to_string(sync.sequence) +
               " · CID " + cidText(sync.cid) + " · " + (taken.empty() ? "nothing waited" : taken);
    });
    for (const int universe : universes) {
        if (alive.expired()) return true;
        if (const auto tell = frame) tell(true, universe);
    }
    return true;
}

bool DmxReceiver::ingest(const std::uint8_t *data, std::size_t size, const Address &from, bool sacn, std::uint32_t card)
{
    const std::weak_ptr<int> alive = m_alive;
    ++m_stats.datagrams;
    // What this machine sends to itself may come by the loopback
    if (card && card != m_card && !isLoopback(from.ip) && from.ip != m_address) {
        ++m_stats.otherInterface;
        return false;
    }
    if (dmx::Sync sync; sacn && dmx::decode(data, size, sync)) return synchronize(sync, from);
    if (!sacn)
        if (const auto packet = timecode::artnet::decode(data, size)) {
            ++m_stats.received;
            say([&] {
                return "RX · Art-Net · timecode " + packet->timecode.toString() + " · " + from.text() + " · stream " +
                       std::to_string(packet->stream);
            });
            if (alive.expired()) return true;
            if (const auto tell = timecode; tell && !packet->stream) tell(packet->timecode);
            return true;
        }
    dmx::Frame f;
    if (!dmx::decode(data, size, sacn, f)) {
        ++m_stats.invalid;
        say([&] { return "RX unsupported · " + from.text() + " · " + std::to_string(size) + " bytes"; });
        return false;
    }
    const auto isOwn = [&](const dmx::Frame &one) { return own && own(one, from); };
    const auto result = m_sources.ingest(f, ipText(from), from.port, now(), isOwn, ownLabel);
    using Outcome = dmx::Sources::Outcome;
    const std::string universe = " · U" + std::to_string(f.universe) + " · ";
    if (result.outcome == Outcome::Terminated) {
        say([&] { return "RX · sACN" + universe + ipText(from) + " · CID " + cidText(f.cid) + " · stream terminated"; });
        return false;
    }
    if (result.outcome != Outcome::Taken && result.outcome != Outcome::Held) return false;
    ++m_stats.received;
    std::string why;
    const bool joined = !f.sync || m_syncGroups.count(f.sync) || follow(&why);
    // Said before anything is told: the stream may be gone afterwards
    const bool others = result.outcome == Outcome::Taken && !result.stream->own;
    const auto details = [&] { return " · priority " + std::to_string(f.priority) + " · CID " + cidText(f.cid); };
    if (result.outcome == Outcome::Held)
        say([&] {
            return "RX · sACN" + universe + ipText(from) + " · seq " + std::to_string(f.sequence) + details() + " · waits for sync U" +
                   std::to_string(f.sync);
        });
    else
        say([&] {
            std::string changes;
            for (const int channel : result.firstChanged)
                changes += (changes.empty() ? "" : ", ") + std::to_string(channel + 1) + "=" + std::to_string(f.values[std::size_t(channel)]);
            if (result.changed > 8) changes += " … (" + std::to_string(result.changed) + " changed)";
            const std::string &name = result.stream->frame.name;
            return "RX · " + std::string(sacn ? "sACN" : "Art-Net") + universe + result.stream->ip + (name.empty() ? "" : " · " + name) +
                   " · seq " + std::to_string(f.sequence) + (sacn ? details() : "") + " · " + (changes.empty() ? "unchanged" : changes);
        });
    if (!joined && !alive.expired())
        if (const auto tell = problem) tell(why);
    if (others && !alive.expired())
        if (const auto tell = frame) tell(sacn, f.universe);
    return true;
}

} // namespace pxs::core::net
