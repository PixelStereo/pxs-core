#include <pxs/core/net/dmx_sender.h>

#include <pxs/core/net/discovery.h>

#include <algorithm>
#include <random>
#include <utility>

namespace pxs::core::net {

namespace {

constexpr int kTerminations = 3;
constexpr std::int64_t kPriorityMs = 1000;
constexpr int kSacnTtl = 4;
constexpr int kOpenAgainMs = 2000;

// The levels of an output in a map keyed by (output, universe): its first entry
template <class Map> auto firstOf(Map &map, std::uint64_t output)
{
    return map.lower_bound({output, 0});
}

DmxSender::Cid randomCid()
{
    DmxSender::Cid cid{};
    std::random_device random;
    for (auto &byte : cid) byte = std::uint8_t(random());
    cid[6] = std::uint8_t((cid[6] & 0x0f) | 0x40); // a random UUID (RFC 4122, version 4)
    cid[8] = std::uint8_t((cid[8] & 0x3f) | 0x80);
    return cid;
}

bool isFrom(const Address &local, const Address &from)
{
    if (!local.port || local.port != from.port) return false;
    if (local.ip) return local.ip == from.ip;
    const auto mine = localAddresses(); // sent from every card: the address is one of this machine's
    return from.ip >> 24 == 127 || std::find(mine.begin(), mine.end(), from.ip) != mine.end();
}

bool isOurs(const dmx::Frame &frame, const DmxSender::Cid &cid)
{
    return std::equal(frame.cid.begin(), frame.cid.end(), cid.begin(), cid.end());
}

} // namespace

struct DmxSender::Link {
    explicit Link(Loop &loop) : socket(loop) {}
    dmx::Output settings;
    UdpSocket socket;
    std::vector<Address> to;             // none: sACN's group, by universe
    std::map<int, std::uint8_t> streams; // the universes on their way (application's numbering) and their sequence
    int timer = 0;                       // its rounds, while it is open
    int checks = 0;                      // whether it works
    bool tried = false, left = false;    // since the last check: a datagram was sent, and one at least left
    std::uint64_t ownedRevision = 0;
    std::int64_t nextPriority = 0;
    std::uint64_t packets = 0;
    std::string error;
};

DmxSender::DmxSender(Loop &loop) : m_loop(loop), m_cid(randomCid()) {}

DmxSender::~DmxSender()
{
    stop();
}

void DmxSender::setOutputs(const std::vector<dmx::Output> &outputs)
{
    for (auto it = m_links.begin(); it != m_links.end();) {
        const auto same = std::find_if(outputs.begin(), outputs.end(), [&](const dmx::Output &o) { return o.id == it->first; });
        if (same != outputs.end() && same->enabled && *same == it->second->settings) {
            ++it;
            continue;
        }
        const std::uint64_t id = it->first;
        close(*it->second);
        it = m_links.erase(it);
        told(id);
    }
    for (const auto &o : outputs)
        if (o.enabled && !m_links.count(o.id)) open(o);
}

void DmxSender::open(const dmx::Output &o)
{
    Link &link = *m_links.emplace(o.id, std::make_unique<Link>(m_loop)).first->second;
    link.settings = o;
    link.error = o.validate();
    if (link.error.empty()) {
        bind(link);
        link.checks = m_loop.every(kOpenAgainMs, [this, &link] { check(link); });
    }
    told(o.id);
}

void DmxSender::bind(Link &link)
{
    const dmx::Output &o = link.settings;
    link.to.clear();
    link.error.clear();
    const bool artNetGroup = o.delivery == dmx::Delivery::Group && !o.sacn();
    if (!link.socket.open({.interfaceAddress = o.interfaceAddress, .ipv6 = false, .broadcast = artNetGroup, .multicastTtl = kSacnTtl}, &link.error))
        return;
    const auto port = std::uint16_t(o.effectivePort());
    if (o.delivery == dmx::Delivery::Unicast)
        for (const auto &d : o.destinations) Address::parse(d, port, link.to.emplace_back());
    else if (artNetGroup) link.to.push_back({broadcastAddress(link.socket.local().ip), port});
    if (!link.timer) link.timer = m_loop.atRate(o.rate, [this, &link] { tick(link); });
}

// What is sent by the socket of a card that went fails, even once the card is back: another socket
void DmxSender::check(Link &link)
{
    const bool works = link.socket.isOpen() && (link.left || !link.tried);
    link.tried = link.left = false;
    if (works) return;
    bind(link);
    if (!link.socket.isOpen()) {
        m_loop.cancel(link.timer);
        link.timer = 0;
    }
    told(link.settings.id);
}

void DmxSender::told(std::uint64_t output) const
{
    if (stateChanged) stateChanged(output);
}

void DmxSender::close(Link &link)
{
    m_loop.cancel(link.timer);
    m_loop.cancel(link.checks);
    link.timer = link.checks = 0;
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
    const auto sendTo = [&](const Address &to) {
        const bool left = link.socket.send(packet, to, &link.error);
        link.tried = true;
        link.left = link.left || left;
        sent = sent && left;
    };
    if (link.to.empty()) {
        Address group;
        Address::parse(dmx::sacnGroup(*wire), std::uint16_t(o.effectivePort()), group);
        sendTo(group);
    }
    for (const Address &a : link.to) sendTo(a);
    if (sent) ++link.packets;
    return sent;
}

void DmxSender::tick(Link &link)
{
    round(link);
    told(link.settings.id);
}

void DmxSender::round(Link &link)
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
        if (it->second.size() >= std::size_t(dmx::kChannelCount) && std::find(it->second.begin(), it->second.end(), 0) == it->second.end())
            continue; // every channel is ours: the priority of the universe says it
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
    const auto links = std::exchange(m_links, {});
    for (const auto &[id, link] : links) {
        close(*link);
        told(id);
    }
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
    if (frame.sacn) return isOurs(frame, m_cid);
    return std::any_of(m_links.begin(), m_links.end(), [&](const auto &entry) { return isFrom(entry.second->socket.local(), from); });
}

// ---- DmxThread

DmxThread::DmxThread() : m_cid(randomCid()) {}

DmxThread::~DmxThread()
{
    stop();
}

void DmxThread::wake()
{
    if (m_awake || !m_thread.joinable()) return;
    m_awake = m_loop.post([] {}); // run() looks at what there is to take after each turn of the loop
}

void DmxThread::setOutputs(const std::vector<dmx::Output> &outputs)
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    if (outputs == m_outputs && (m_thread.joinable() || outputs.empty())) return;
    m_outputs = outputs;
    m_outputsChanged = true;
    if (!m_thread.joinable()) {
        m_quit = false;
        m_thread = std::thread([this] { run(); });
    }
    wake();
}

void DmxThread::submit(dmx::Universes levels, dmx::Universes owned)
{
    std::optional<Levels> next(Levels{std::move(levels), std::move(owned)}); // then those not taken, freed without the lock
    const std::lock_guard<std::mutex> lock(m_mutex);
    m_levels.swap(next);
    wake();
}

void DmxThread::stop()
{
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_quit = true;
        wake();
    }
    if (m_thread.joinable()) m_thread.join();
    const std::lock_guard<std::mutex> lock(m_mutex);
    m_outputs.clear();
    m_levels.reset();
    m_states.clear();
}

DmxThread::State DmxThread::state(std::uint64_t output) const
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_states.find(output);
    return it == m_states.end() ? State{} : it->second;
}

DmxThread::Cid DmxThread::cid() const
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    return m_cid;
}

void DmxThread::setCid(const Cid &cid)
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    m_cid = cid;
    wake();
}

bool DmxThread::owns(const dmx::Frame &frame, const Address &from) const
{
    std::vector<Address> locals;
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (frame.sacn) return isOurs(frame, m_cid);
        for (const auto &[id, state] : m_states) locals.push_back(state.local);
    }
    return std::any_of(locals.begin(), locals.end(), [&](const Address &local) { return isFrom(local, from); });
}

void DmxThread::run()
{
    DmxSender sender(m_loop); // the thread's: its sockets live and die here
    sender.stateChanged = [&](std::uint64_t output) {
        const State state = sender.state(output);
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_states[output] = state;
    };
    while (true) {
        std::optional<std::vector<dmx::Output>> outputs;
        std::optional<Levels> levels;
        Cid cid;
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            m_awake = false;
            if (m_quit) return;
            if (std::exchange(m_outputsChanged, false)) outputs = m_outputs;
            levels = std::exchange(m_levels, {});
            cid = m_cid;
        }
        sender.setCid(cid);
        if (levels) sender.submit(std::move(levels->levels), std::move(levels->owned));
        if (outputs) sender.setOutputs(*outputs);
        m_loop.runOnce(1000);
    }
}

} // namespace pxs::core::net
