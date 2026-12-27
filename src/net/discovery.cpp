#include <pxs/core/net/discovery.h>

#include "interfaces.h"
#include "socket.h"

#ifdef _WIN32
#include <iphlpapi.h>
#else
#include <ifaddrs.h>
#include <net/if.h>
#endif

#include <algorithm>
#include <map>
#include <mutex>
#include <random>

namespace pxs::core::net {

namespace {

constexpr std::uint32_t kGroup = 0xE00000FB; // 224.0.0.251

std::vector<std::uint32_t> addressesOf(const std::vector<Interface> &list)
{
    std::vector<std::uint32_t> out;
    out.reserve(list.size());
    for (const Interface &i : list) out.push_back(i.address);
    return out;
}

std::vector<Interface> systemInterfaces(bool multicastOnly)
{
    startNetwork();
    std::vector<Interface> out;
    const auto add = [&out, multicastOnly](const sockaddr *address, std::uint32_t netmask, std::uint32_t index) {
        const std::uint32_t a = ntohl(reinterpret_cast<const sockaddr_in *>(address)->sin_addr.s_addr);
        if (multicastOnly || !mdns::isLoopback(a)) out.push_back({a, netmask, index});
    };
#ifdef _WIN32
    ULONG size = 16 * 1024;
    std::vector<unsigned char> buffer;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 3 && result == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buffer.resize(size);
        result = ::GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr,
                                        reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data()), &size);
    }
    if (result != NO_ERROR) return out;
    for (auto *i = reinterpret_cast<const IP_ADAPTER_ADDRESSES *>(buffer.data()); i; i = i->Next) {
        if (i->OperStatus != IfOperStatusUp) continue;
        if (multicastOnly ? (i->Flags & IP_ADAPTER_NO_MULTICAST) != 0 : i->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (auto *u = i->FirstUnicastAddress; u; u = u->Next)
            if (u->Address.lpSockaddr->sa_family == AF_INET) {
                const unsigned prefix = std::min<unsigned>(u->OnLinkPrefixLength, 32);
                add(u->Address.lpSockaddr, prefix ? ~std::uint32_t(0) << (32 - prefix) : 0, i->IfIndex);
            }
    }
#else
    ifaddrs *list = nullptr;
    if (::getifaddrs(&list) != 0) return out;
    for (const ifaddrs *i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
        const unsigned flags = i->ifa_flags;
        if (!(flags & IFF_UP) || !(flags & IFF_RUNNING)) continue;
        if (multicastOnly ? !(flags & IFF_MULTICAST) : (flags & IFF_LOOPBACK) != 0) continue;
        add(i->ifa_addr, i->ifa_netmask ? ntohl(reinterpret_cast<const sockaddr_in *>(i->ifa_netmask)->sin_addr.s_addr) : 0,
            ::if_nametoindex(i->ifa_name));
    }
    ::freeifaddrs(list);
#endif
    return out;
}

// The group on every card, on UDP 5353 shared with whoever else listens (the system's own responder). The cards come and go, and an
// application is often started before its network is: when they change, the socket is opened again
class Group {
public:
    static constexpr int kLookMs = 2000; // how often to look at the cards

    Group(Loop &loop, std::function<void(Handle)> readable) : m_loop(loop), m_readable(std::move(readable)) {}
    ~Group() { close(); }
    Group(const Group &) = delete;
    Group &operator=(const Group &) = delete;

    explicit operator bool() const { return bool(m_fd); }
    std::vector<std::uint32_t> addresses() const { return addressesOf(m_links); }
    std::vector<mdns::Link> links() const
    {
        std::vector<mdns::Link> out;
        out.reserve(m_links.size());
        for (const Interface &i : m_links) out.push_back({i.address, i.netmask});
        return out;
    }
    // Those to say to who asked from there: see addressesOn()
    std::vector<std::uint32_t> addressesFor(const sockaddr_in &from) const
    {
        const std::uint32_t source = ntohl(from.sin_addr.s_addr);
        for (const Interface &i : m_links)
            if (mdns::onLink(source, i.address, i.netmask)) return addressesOn(i);
        return addresses();
    }
    std::uint16_t port() const { return boundPort(m_fd.get()); }
    bool hears(const sockaddr_in &from) const // what comes from elsewhere than our links is neither answered nor believed
    {
        const std::uint32_t source = ntohl(from.sin_addr.s_addr);
        return mdns::isLoopback(source) || std::any_of(m_links.begin(), m_links.end(),
                                                       [source](const Interface &i) { return mdns::onLink(source, i.address, i.netmask); });
    }

    // Whether the cards are others than at the last look
    bool look()
    {
        m_links = listInterfaces(false);
        std::vector<Interface> cards = listInterfaces(true);
        const bool changed = cards != m_cards;
        m_cards = std::move(cards);
        return changed;
    }

    // False: the port cannot be used. `anyPort`: then one of its own, to ask from
    bool open(std::string &error, bool anyPort = false)
    {
        close();
        m_fd = makeSocket(AF_INET, SOCK_DGRAM);
        const int on = 1;
        if (m_fd && !anyPort) {
            setOption(m_fd.get(), SOL_SOCKET, SO_REUSEADDR, on);
#ifdef SO_REUSEPORT
            setOption(m_fd.get(), SOL_SOCKET, SO_REUSEPORT, on);
#endif
        }
        if (!m_fd || !bindTo(m_fd.get(), ipv4(0, anyPort ? 0 : mdns::kPort))) {
            error = systemError();
            m_fd.reset();
            return false;
        }
        for (const Interface &card : m_cards)
            if (join(card.address)) m_joined.push_back(card);
        if (m_joined.empty()) join(0);
        m_loop.watch(m_fd.get(), [this](bool readable, bool) {
            if (readable) m_readable(m_fd.get());
        });
        return true;
    }

    void close()
    {
        if (m_fd) m_loop.unwatch(m_fd.get());
        m_fd.reset();
        m_joined.clear();
    }

    // To the group, once on each card. `packetFor` makes the packet of a card from the addresses to say there
    void send(const std::function<mdns::Bytes(const std::vector<std::uint32_t> &)> &packetFor, const Log &log)
    {
        if (!m_fd || m_cards.empty()) return; // no network yet
        const sockaddr_in to = ipv4(kGroup, mdns::kPort);
        const MulticastByte ttl = 255, loop = 1;
        setOption(m_fd.get(), IPPROTO_IP, IP_MULTICAST_TTL, ttl);
        setOption(m_fd.get(), IPPROTO_IP, IP_MULTICAST_LOOP, loop);
        bool sent = false;
        const auto send = [&](const std::vector<std::uint32_t> &addresses) {
            const mdns::Bytes packet = packetFor(addresses);
            sent = sendDatagram(m_fd.get(), packet.data(), packet.size(), to) || sent;
        };
        for (const Interface &card : m_joined) {
            in_addr a{};
            a.s_addr = htonl(card.address);
            if (setOption(m_fd.get(), IPPROTO_IP, IP_MULTICAST_IF, a)) send(addressesOn(card));
        }
        if (m_joined.empty()) send(addresses());
        if (!sent && log) log("mDNS: cannot send to the group: " + systemError());
    }

    void reply(const mdns::Bytes &packet, const sockaddr_in &to) { sendDatagram(m_fd.get(), packet.data(), packet.size(), to); }

private:
    // The addresses of a card, and not those of the others (RFC 6762, section 6.2): who hears one there may have no way to it. Only this
    // machine hears the loopback, and it reaches them all
    std::vector<std::uint32_t> addressesOn(const Interface &card) const
    {
        std::vector<std::uint32_t> out;
        for (const Interface &i : m_links)
            if (i.address == card.address || (i.index && i.index == card.index)) out.push_back(i.address);
        return out.empty() ? addresses() : out;
    }
    bool join(std::uint32_t card)
    {
        ip_mreq m{};
        m.imr_multiaddr.s_addr = htonl(kGroup);
        m.imr_interface.s_addr = htonl(card);
        return setOption(m_fd.get(), IPPROTO_IP, IP_ADD_MEMBERSHIP, m);
    }
    Loop &m_loop;
    std::function<void(Handle)> m_readable;
    Fd m_fd;
    std::vector<Interface> m_cards, m_links; // those that multicast, and those with an address on a network, at the last look
    std::vector<Interface> m_joined;         // the cards it hears and sends on
};

// What the Announcers of this program announce, for its Discoveries to know their own
class OwnServices {
public:
    static OwnServices &get()
    {
        static OwnServices all;
        return all;
    }
    void set(const void *announcer, std::vector<mdns::Service> services)
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (services.empty()) m_services.erase(announcer);
        else m_services[announcer] = std::move(services);
    }
    bool has(const std::string &type, std::uint16_t port) const
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        for (const auto &[announcer, services] : m_services)
            for (const mdns::Service &s : services)
                if (s.port == port && s.type == type) return true;
        return false;
    }

private:
    mutable std::mutex m_mutex;
    std::map<const void *, std::vector<mdns::Service>> m_services;
};

template <class Each> void readDatagrams(Handle fd, Each each)
{
    std::uint8_t data[9000];
    for (int i = 0; i < 64; ++i) { // what else came waits for the next turn: a flood must not hold the loop
        sockaddr_in from{};
        const long size = receiveDatagram(fd, data, sizeof data, from);
        if (size < 0) return;
        each(data, static_cast<std::size_t>(size), from);
    }
}

} // namespace

InterfaceList listInterfaces = systemInterfaces;

std::vector<std::uint32_t> localAddresses()
{
    return addressesOf(listInterfaces(false));
}

std::uint32_t broadcastAddress(std::uint32_t local)
{
    if (mdns::isLoopback(local)) return 0x7FFFFFFF; // 127.255.255.255
    for (const Interface &i : listInterfaces(false))
        if (local && i.address == local) return i.address | ~i.netmask;
    return 0xFFFFFFFF;
}

std::string localHostName()
{
    startNetwork();
    char name[256] = {};
    return ::gethostname(name, sizeof name - 1) == 0 ? std::string(name) : std::string();
}

// ---------------------------------------------------------------------------
// The name is asked for three times, then announced twice (RFC 6762, section 8), at the start and each time the cards change
struct Announcer::State {
    State(Announcer &a, Loop &l)
        : self(a), loop(l), group(l, [this](Handle fd) {
              readDatagrams(fd, [this](const std::uint8_t *data, std::size_t size, const sockaddr_in &from) { heard(data, size, from); });
          })
    {
    }
    Announcer &self;
    Loop &loop;
    Group group;
    mdns::Responder responder;
    int step = 0, look = 0; // timers
    int asked = 0;
    bool announced = false;
    int conflicts = 0;

    void ask(int inMs)
    {
        announced = false;
        asked = 0;
        loop.cancel(step);
        step = loop.after(inMs, [this] { next(); });
    }
    static int soon() { return static_cast<int>(std::random_device{}() % 250); } // machines that start together do not all speak at once

    void next()
    {
        if (asked < 3) {
            ++asked;
            step = loop.after(250, [this] { next(); });
            group.send([this](const auto &) { return responder.probe(); }, self.log);
            return;
        }
        const bool again = announced;
        announced = true;
        step = again ? 0 : loop.after(1000, [this] { next(); });
        announce();
        if (!again && self.log) self.log("OSCQuery announced on the network as \"" + responder.instance() + "\"");
    }

    void announce(std::uint32_t ttl = 120)
    {
        group.send([this, ttl](const auto &addresses) { return responder.announcement(addresses, ttl); }, self.log);
    }

    void heard(const std::uint8_t *data, std::size_t size, const sockaddr_in &from)
    {
        const bool asks = responder.asks(data, size);
        if (!asks && !responder.contradicted(data, size)) return; // most of what is said on the network
        if (!group.hears(from)) return;
        if (!asks) { // another service has this name: it is asked for again, then left to who answers
            if (!announced) {
                const std::string taken = responder.instance();
                responder.rename();
                if (self.log)
                    self.log("OSCQuery: \"" + taken + "\" is another one's on the network, \"" + responder.instance() + "\" is asked for");
            }
            ask(++conflicts > 15 ? 5000 : soon());
        } else if (!announced) {
            if (responder.yields(data, size)) ask(1000); // asked for by two at the same moment: the other one goes first
        } else if (const auto a = responder.answer(data, size, ntohs(from.sin_port), group.addressesFor(from), Loop::nowMs())) {
            if (a->unicast) group.reply(a->packet, from);
            else announce();
        }
    }

    void lookAtTheCards()
    {
        const bool changed = group.look();
        if (!changed && group) return;
        std::string error;
        if (group.open(error)) ask(soon());
        else if (changed && self.log) self.log("OSCQuery: cannot announce on the network (mDNS): " + error);
    }
};

Announcer::Announcer(Loop &loop) : m_state(std::make_unique<State>(*this, loop))
{
}
Announcer::~Announcer() { stop(); }
bool Announcer::running() const
{
    return m_state->look != 0;
}

bool Announcer::start(const std::string &instance, const std::vector<mdns::Service> &services)
{
    stop();
    State &s = *m_state;
    s.responder = mdns::Responder(instance, mdns::hostLabel(localHostName()), services);
    s.conflicts = 0;
    s.group.look();
    std::string error;
    if (!s.group.open(error)) {
        if (log) log("OSCQuery: cannot announce on the network (mDNS): " + error);
        return false;
    }
    OwnServices::get().set(this, services);
    s.look = s.loop.every(Group::kLookMs, [&s] { s.lookAtTheCards(); });
    s.ask(State::soon());
    return true;
}

void Announcer::stop()
{
    State &s = *m_state;
    if (!running()) return;
    s.loop.cancel(s.step);
    s.loop.cancel(s.look);
    s.step = s.look = 0;
    if (s.announced) s.announce(0); // goodbye: dropped from the caches
    s.announced = false;
    s.group.close();
    OwnServices::get().set(this, {});
}

// ---------------------------------------------------------------------------
struct Discovery::State {
    State(Discovery &d, Loop &l) : self(d), loop(l), group(l, [this](Handle fd) { read(fd); }) {}
    Discovery &self;
    Loop &loop;
    Group group;
    mdns::Browser browser;
    std::string type;
    int ask = 0, look = 0, expire = 0;
    std::shared_ptr<int> run; // a callback that stops the discovery ends the events being told

    bool open(bool tellWhy)
    {
        std::string error;
        if (group.open(error)) return true;
        if (tellWhy && self.log) self.log("OSCQuery discovery: cannot use mDNS on UDP 5353: " + error);
        if (group.open(error, true)) return true;
        if (tellWhy && self.log) self.log("OSCQuery discovery: cannot open a fallback UDP port: " + error);
        return false;
    }
    void question() // a legacy unicast query uses a port of its own and a nonzero transaction ID
    {
        group.send([this](const auto &) { return mdns::buildQuery(type, group.port() == mdns::kPort ? 0 : 1); }, self.log);
    }
    void read(Handle fd)
    {
        std::vector<mdns::Browser::Event> events;
        readDatagrams(fd, [this, &events](const std::uint8_t *data, std::size_t size, const sockaddr_in &from) {
            if (!group.hears(from)) return;
            for (auto &e : browser.handle(data, size, Loop::nowMs())) events.push_back(std::move(e));
        });
        tell(events);
    }
    // A port of this program's, on this machine: no other program has it
    mdns::Device marked(mdns::Device d) const
    {
        const auto here = [&] {
            if (!d.address) return d.host == mdns::hostLabel(localHostName()) + ".local";
            const auto own = group.addresses();
            return mdns::isLoopback(d.address) || std::find(own.begin(), own.end(), d.address) != own.end();
        };
        d.own = OwnServices::get().has(type, d.port) && here();
        return d;
    }
    void tell(const std::vector<mdns::Browser::Event> &events)
    {
        const std::weak_ptr<int> running = run;
        for (const auto &e : events) {
            const auto &callback = e.found ? self.found : self.lost;
            if (callback) callback(marked(e.device));
            if (running.expired()) return;
        }
    }
};

Discovery::Discovery(Loop &loop) : m_state(std::make_unique<State>(*this, loop))
{
}
Discovery::~Discovery() { stop(); }
std::vector<mdns::Device> Discovery::devices() const
{
    auto all = m_state->browser.devices();
    for (mdns::Device &d : all) d = m_state->marked(std::move(d));
    return all;
}

bool Discovery::start(const std::string &serviceType)
{
    stop();
    State &s = *m_state;
    s.type = serviceType;
    s.browser = mdns::Browser(serviceType);
    s.group.look();
    s.browser.setLinks(s.group.links());
    if (!s.open(true)) return false;
    s.run = std::make_shared<int>(0);
    s.ask = s.loop.every(5000, [&s] { s.question(); });
    s.look = s.loop.every(Group::kLookMs, [&s] {
        const bool changed = s.group.look();
        const std::weak_ptr<int> running = s.run;
        if (changed) s.tell(s.browser.setLinks(s.group.links()));
        if (running.expired()) return; // stopped by who was told
        if ((changed || !s.group) && s.open(changed)) s.question();
    });
    s.expire = s.loop.every(1000, [&s] { s.tell(s.browser.expire(Loop::nowMs())); });
    s.question();
    return true;
}

void Discovery::stop()
{
    State &s = *m_state;
    if (!s.run) return;
    s.run.reset();
    s.loop.cancel(s.ask);
    s.loop.cancel(s.look);
    s.loop.cancel(s.expire);
    s.group.close();
    s.browser.clear();
}

} // namespace pxs::core::net
