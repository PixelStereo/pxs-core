#include <pxs/core/net/discovery.h>

#include "socket.h"

#include <ifaddrs.h>
#include <net/if.h>

#include <algorithm>

namespace pxs::core::net {

namespace {

constexpr std::uint32_t kGroup = 0xE00000FB; // 224.0.0.251

// The running multicast interfaces' IPv4 addresses, the loopback among them when asked
std::vector<std::uint32_t> interfaces(bool multicastOnly)
{
    std::vector<std::uint32_t> out;
    ifaddrs *list = nullptr;
    if (::getifaddrs(&list) != 0) return out;
    for (const ifaddrs *i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
        const unsigned flags = i->ifa_flags;
        if (!(flags & IFF_UP) || !(flags & IFF_RUNNING)) continue;
        if (multicastOnly ? !(flags & IFF_MULTICAST) : (flags & IFF_LOOPBACK) != 0) continue;
        const std::uint32_t a = ntohl(reinterpret_cast<const sockaddr_in *>(i->ifa_addr)->sin_addr.s_addr);
        if (multicastOnly || !mdns::isLoopback(a)) out.push_back(a);
    }
    ::freeifaddrs(list);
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
    ::setsockopt(fd.get(), SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
#ifdef SO_REUSEPORT
    ::setsockopt(fd.get(), SOL_SOCKET, SO_REUSEPORT, &on, sizeof on);
#endif
    const sockaddr_in any = ipv4(0, mdns::kPort);
    if (::bind(fd.get(), generic(any), sizeof any) != 0) {
        error = systemError();
        return {};
    }
    const auto join = [&fd](std::uint32_t iface) {
        ip_mreq m{};
        m.imr_multiaddr.s_addr = htonl(kGroup);
        m.imr_interface.s_addr = htonl(iface);
        return ::setsockopt(fd.get(), IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof m) == 0;
    };
    joined.clear();
    for (std::uint32_t iface : interfaces(true))
        if (join(iface)) joined.push_back(iface);
    if (joined.empty() && !join(0)) {
        error = systemError();
        return {};
    }
    return fd;
}

// To the group, once on each interface
void sendGroup(int fd, const std::vector<std::uint32_t> &ifaces, const mdns::Bytes &packet, Log &log)
{
    const sockaddr_in to = ipv4(kGroup, mdns::kPort);
    const unsigned char ttl = 255, loop = 1;
    ::setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl);
    ::setsockopt(fd, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof loop);
    bool sent = false;
    const auto send = [&] { sent = ::sendto(fd, packet.data(), packet.size(), kSendFlags, generic(to), sizeof to) >= 0 || sent; };
    for (std::uint32_t iface : ifaces) {
        in_addr a{};
        a.s_addr = htonl(iface);
        if (::setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &a, sizeof a) == 0) send();
    }
    if (ifaces.empty()) send();
    if (!sent && log) log("mDNS: cannot send to the group: " + systemError());
}

template <class Handle> void readDatagrams(int fd, Handle handle)
{
    std::uint8_t data[9000];
    for (int i = 0; i < 64; ++i) { // what else came waits for the next turn: a flood must not hold the loop
        sockaddr_in from{};
        socklen_t n = sizeof from;
        const ssize_t size = ::recvfrom(fd, data, sizeof data, 0, generic(from), &n);
        if (size < 0) return;
        handle(data, static_cast<std::size_t>(size), from);
    }
}

} // namespace

std::vector<std::uint32_t> localAddresses() { return interfaces(false); }

std::string localHostName()
{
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
            const auto a = state.responder.answer(data, size, ntohs(from.sin_port), localAddresses(), Loop::nowMs());
            if (!a) return;
            if (a->unicast) ::sendto(state.fd.get(), a->packet.data(), a->packet.size(), kSendFlags, generic(from), sizeof from);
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
        const sockaddr_in any = ipv4(0, 0);
        if (!s.fd || ::bind(s.fd.get(), generic(any), sizeof any) != 0) {
            if (log) log("OSCQuery discovery: cannot open a fallback UDP port: " + systemError());
            s.fd.reset();
            return false;
        }
        s.ifaces = interfaces(true);
    }
    s.port = boundPort(s.fd.get());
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
        readDatagrams(m_state->fd.get(), [this, &events](const std::uint8_t *data, std::size_t size, const sockaddr_in &) {
            for (auto &e : m_state->browser.handle(data, size, Loop::nowMs())) events.push_back(std::move(e));
        });
        tell(events);
    });
    const auto ask = [this] {
        State &state = *m_state;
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
