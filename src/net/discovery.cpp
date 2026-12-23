#include <pxs/core/net/discovery.h>

#include "socket.h"

#ifdef _WIN32
#include <iphlpapi.h>
#else
#include <ifaddrs.h>
#include <net/if.h>
#endif

#include <algorithm>

namespace pxs::core::net {

namespace {

constexpr std::uint32_t kGroup = 0xE00000FB; // 224.0.0.251

struct Interface {
    std::uint32_t address = 0, netmask = 0;
};

std::vector<std::uint32_t> addressesOf(const std::vector<Interface> &list)
{
    std::vector<std::uint32_t> out;
    out.reserve(list.size());
    for (const Interface &i : list) out.push_back(i.address);
    return out;
}

bool onALink(const std::vector<Interface> &list, std::uint32_t source)
{
    return mdns::isLoopback(source) ||
           std::any_of(list.begin(), list.end(), [source](const Interface &i) { return mdns::onLink(source, i.address, i.netmask); });
}

// The running multicast interfaces' IPv4 addresses and netmasks, the loopback among them when asked
std::vector<Interface> interfaces(bool multicastOnly)
{
    startNetwork();
    std::vector<Interface> out;
    const auto add = [&out, multicastOnly](const sockaddr *address, std::uint32_t netmask) {
        const std::uint32_t a = ntohl(reinterpret_cast<const sockaddr_in *>(address)->sin_addr.s_addr);
        if (multicastOnly || !mdns::isLoopback(a)) out.push_back({a, netmask});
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
                add(u->Address.lpSockaddr, prefix ? ~std::uint32_t(0) << (32 - prefix) : 0);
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
        add(i->ifa_addr, i->ifa_netmask ? ntohl(reinterpret_cast<const sockaddr_in *>(i->ifa_netmask)->sin_addr.s_addr) : 0);
    }
    ::freeifaddrs(list);
#endif
    return out;
}

// UDP 5353, shared with whoever else listens (the system's own responder), in the group on every interface
Fd openMulticast(std::vector<std::uint32_t> &joined, std::string &error)
{
    Fd fd = makeSocket(AF_INET, SOCK_DGRAM);
    if (!fd) {
        error = systemError();
        return {};
    }
    const int on = 1;
    setOption(fd.get(), SOL_SOCKET, SO_REUSEADDR, on);
#ifdef SO_REUSEPORT
    setOption(fd.get(), SOL_SOCKET, SO_REUSEPORT, on);
#endif
    if (!bindTo(fd.get(), ipv4(0, mdns::kPort))) {
        error = systemError();
        return {};
    }
    const auto join = [&fd](std::uint32_t iface) {
        ip_mreq m{};
        m.imr_multiaddr.s_addr = htonl(kGroup);
        m.imr_interface.s_addr = htonl(iface);
        return setOption(fd.get(), IPPROTO_IP, IP_ADD_MEMBERSHIP, m);
    };
    joined.clear();
    for (const Interface &iface : interfaces(true))
        if (join(iface.address)) joined.push_back(iface.address);
    if (joined.empty() && !join(0)) {
        error = systemError();
        return {};
    }
    return fd;
}

// To the group, once on each interface
void sendGroup(Handle fd, const std::vector<std::uint32_t> &ifaces, const mdns::Bytes &packet, Log &log)
{
    const sockaddr_in to = ipv4(kGroup, mdns::kPort);
    const MulticastByte ttl = 255, loop = 1;
    setOption(fd, IPPROTO_IP, IP_MULTICAST_TTL, ttl);
    setOption(fd, IPPROTO_IP, IP_MULTICAST_LOOP, loop);
    bool sent = false;
    const auto send = [&] { sent = sendDatagram(fd, packet.data(), packet.size(), to) || sent; };
    for (std::uint32_t iface : ifaces) {
        in_addr a{};
        a.s_addr = htonl(iface);
        if (setOption(fd, IPPROTO_IP, IP_MULTICAST_IF, a)) send();
    }
    if (ifaces.empty()) send();
    if (!sent && log) log("mDNS: cannot send to the group: " + systemError());
}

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

std::vector<std::uint32_t> localAddresses() { return addressesOf(interfaces(false)); }

std::uint32_t broadcastAddress(std::uint32_t local)
{
    if (mdns::isLoopback(local)) return 0x7FFFFFFF; // 127.255.255.255
    for (const Interface &i : interfaces(false))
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
struct Announcer::State {
    explicit State(Loop &l) : loop(l) {}
    Loop &loop;
    Fd fd;
    std::vector<std::uint32_t> ifaces;
    mdns::Responder responder;
    int again = 0;
};

Announcer::Announcer(Loop &loop) : m_state(std::make_unique<State>(loop)) {}
Announcer::~Announcer() { stop(); }
bool Announcer::running() const { return bool(m_state->fd); }

bool Announcer::start(const std::string &instance, const std::vector<mdns::Service> &services)
{
    stop();
    State &s = *m_state;
    std::string error;
    s.fd = openMulticast(s.ifaces, error);
    if (!s.fd) {
        if (log) log("OSCQuery: cannot announce on the network (mDNS): " + error);
        return false;
    }
    s.responder = mdns::Responder(instance, mdns::hostLabel(localHostName()), services);
    s.loop.watch(s.fd.get(), [this](bool readable, bool) {
        if (!readable) return;
        State &state = *m_state;
        readDatagrams(state.fd.get(), [this, &state](const std::uint8_t *data, std::size_t size, const sockaddr_in &from) {
            if (!state.responder.asks(data, size)) return; // most of what is said on the network is not for us: no interface to look up for it
            const auto links = interfaces(false);
            if (!onALink(links, ntohl(from.sin_addr.s_addr))) return; // not from this link
            const auto a = state.responder.answer(data, size, ntohs(from.sin_port), addressesOf(links), Loop::nowMs());
            if (!a) return;
            if (a->unicast) sendDatagram(state.fd.get(), a->packet.data(), a->packet.size(), from);
            else sendGroup(state.fd.get(), state.ifaces, a->packet, log);
        });
    });
    const auto announce = [this] { sendGroup(m_state->fd.get(), m_state->ifaces, m_state->responder.announcement(localAddresses()), log); };
    announce();
    s.again = s.loop.after(1000, announce);
    if (log) log("OSCQuery announced on the network as \"" + instance + "\"");
    return true;
}

void Announcer::stop()
{
    State &s = *m_state;
    if (!s.fd) return;
    sendGroup(s.fd.get(), s.ifaces, s.responder.announcement(localAddresses(), 0), log); // goodbye: dropped from the caches
    s.loop.cancel(s.again);
    s.loop.unwatch(s.fd.get());
    s.fd.reset();
}

// ---------------------------------------------------------------------------
struct Discovery::State {
    explicit State(Loop &l) : loop(l) {}
    Loop &loop;
    Fd fd;
    std::vector<std::uint32_t> ifaces;
    std::vector<Interface> links; // what is on this link, looked at again with each question
    mdns::Browser browser;
    std::string type;
    std::uint16_t port = 0;
    int ask = 0, expire = 0;
    std::shared_ptr<int> run; // a callback that stops the discovery ends the events being told
};

Discovery::Discovery(Loop &loop) : m_state(std::make_unique<State>(loop)) {}
Discovery::~Discovery() { stop(); }
std::vector<mdns::Device> Discovery::devices() const { return m_state->browser.devices(); }

bool Discovery::start(const std::string &serviceType)
{
    stop();
    State &s = *m_state;
    s.type = serviceType;
    s.browser = mdns::Browser(serviceType);
    std::string error;
    s.fd = openMulticast(s.ifaces, error);
    if (!s.fd) {
        if (log) log("OSCQuery discovery: cannot use mDNS on UDP 5353: " + error);
        s.fd = makeSocket(AF_INET, SOCK_DGRAM);
        if (!s.fd || !bindTo(s.fd.get(), ipv4(0, 0))) {
            if (log) log("OSCQuery discovery: cannot open a fallback UDP port: " + systemError());
            s.fd.reset();
            return false;
        }
        s.ifaces = addressesOf(interfaces(true));
    }
    s.port = boundPort(s.fd.get());
    s.links = interfaces(false);
    s.run = std::make_shared<int>(0);
    const auto tell = [this](const std::vector<mdns::Browser::Event> &events) {
        const std::weak_ptr<int> run = m_state->run;
        for (const auto &e : events) {
            const auto &callback = e.found ? found : lost;
            if (callback) callback(e.device);
            if (run.expired()) return;
        }
    };
    s.loop.watch(s.fd.get(), [this, tell](bool readable, bool) {
        if (!readable) return;
        std::vector<mdns::Browser::Event> events;
        readDatagrams(m_state->fd.get(), [this, &events](const std::uint8_t *data, std::size_t size, const sockaddr_in &from) {
            if (!onALink(m_state->links, ntohl(from.sin_addr.s_addr))) return; // not said on this link: not believed
            for (auto &e : m_state->browser.handle(data, size, Loop::nowMs())) events.push_back(std::move(e));
        });
        tell(events);
    });
    const auto ask = [this] {
        State &state = *m_state;
        state.links = interfaces(false);
        // A legacy unicast query uses an ephemeral source port and a nonzero transaction ID
        sendGroup(state.fd.get(), state.ifaces, mdns::buildQuery(state.type, state.port == mdns::kPort ? 0 : 1), log);
    };
    s.ask = s.loop.every(5000, ask);
    s.expire = s.loop.every(1000, [this, tell] { tell(m_state->browser.expire(Loop::nowMs())); });
    ask();
    return true;
}

void Discovery::stop()
{
    State &s = *m_state;
    s.run.reset();
    if (!s.fd) return;
    s.loop.cancel(s.ask);
    s.loop.cancel(s.expire);
    s.loop.unwatch(s.fd.get());
    s.fd.reset();
    s.browser.clear();
}

} // namespace pxs::core::net
