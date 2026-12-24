#include <pxs/core/net/udp.h>

#include "socket.h"

#include <algorithm>

namespace pxs::core::net {

namespace {

constexpr int kPortAttempts = 8; // to find a port that is free in both families

sockaddr_in socketAddress(const Address &a) { return ipv4(a.ip, a.port); }
sockaddr_in6 socketAddress(const Address::V6 &v6, std::uint16_t port)
{
    sockaddr_in6 a{};
    a.sin6_family = AF_INET6;
    a.sin6_port = htons(port);
    a.sin6_scope_id = v6.scope;
    std::memcpy(&a.sin6_addr, v6.bytes.data(), v6.bytes.size());
    return a;
}

Address addressOf(const sockaddr_in &a) { return {ntohl(a.sin_addr.s_addr), ntohs(a.sin_port)}; }
Address addressOf(const sockaddr_in6 &a)
{
    Address out{0, ntohs(a.sin6_port), Address::V6{}};
    std::memcpy(out.v6->bytes.data(), &a.sin6_addr, out.v6->bytes.size());
    out.v6->scope = a.sin6_scope_id;
    if (!IN6_IS_ADDR_V4MAPPED(&a.sin6_addr)) return out;
    const auto &b = out.v6->bytes;
    return {std::uint32_t(b[12]) << 24 | std::uint32_t(b[13]) << 16 | std::uint32_t(b[14]) << 8 | b[15], out.port};
}

} // namespace

bool Address::parse(const std::string &text, std::uint16_t port, Address &out)
{
    in_addr v4{};
    if (::inet_pton(AF_INET, text.c_str(), &v4) == 1) {
        out = {ntohl(v4.s_addr), port};
        return true;
    }
    const bool brackets = text.size() > 2 && text.front() == '[' && text.back() == ']';
    const std::string host = brackets ? text.substr(1, text.size() - 2) : text;
    if (host.find(':') == std::string::npos) return false;
    // Not inet_pton(): it does not read the card of a link-local address
    startNetwork();
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_INET6;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_flags = AI_NUMERICHOST; // nothing is looked up
    if (::getaddrinfo(host.c_str(), nullptr, &hints, &found) != 0 || !found) return false;
    sockaddr_in6 a{};
    std::memcpy(&a, found->ai_addr, std::min(sizeof a, std::size_t(found->ai_addrlen)));
    ::freeaddrinfo(found);
    out = addressOf(a);
    out.port = port;
    return true;
}

std::string Address::text() const
{
    if (v6) {
        char host[NI_MAXHOST] = {};
        const sockaddr_in6 a = socketAddress(*v6, port);
        startNetwork();
        if (::getnameinfo(generic(a), static_cast<Length>(sizeof a), host, sizeof host, nullptr, 0, NI_NUMERICHOST) != 0) host[0] = '\0';
        return "[" + std::string(host) + "]:" + std::to_string(port);
    }
    std::string s;
    for (int shift = 24; shift >= 0; shift -= 8) s += std::to_string((ip >> shift) & 0xff) + (shift ? "." : ":");
    return s + std::to_string(port);
}

struct UdpSocket::State {
    Loop &loop;
    Fd v4, v6; // one or both, on the same port
    Address at; // the interface it was opened on
    Address groups; // and the one its groups are joined on
    std::uint32_t arrival = 0;
    bool taken = false;
    explicit State(Loop &l) : loop(l) {}
    Handle any() const { return v4 ? v4.get() : v6.get(); }
};

UdpSocket::UdpSocket(Loop &loop) : m(std::make_shared<State>(loop))
{
}
UdpSocket::~UdpSocket()
{
    close();
}

bool UdpSocket::isOpen() const
{
    return m->v4 || m->v6;
}

bool UdpSocket::portTaken() const
{
    return m->taken;
}

void UdpSocket::close()
{
    for (Fd *fd : {&m->v4, &m->v6}) {
        if (!*fd) continue;
        m->loop.unwatch(fd->get());
        fd->reset();
    }
}

namespace {

// Bound, or none and why
template <class T, class Prepare>
Fd boundSocket(int family, const UdpSocket::Options &options, const T &at, int &error, const Prepare &prepareFamily)
{
    Fd fd = makeSocket(family, SOCK_DGRAM);
    if (fd) {
        const int on = 1;
        if (options.shared) {
            setOption(fd.get(), SOL_SOCKET, SO_REUSEADDR, on);
#ifdef SO_REUSEPORT
            setOption(fd.get(), SOL_SOCKET, SO_REUSEPORT, on);
#endif
        }
        if (options.receiveBuffer) setOption(fd.get(), SOL_SOCKET, SO_RCVBUF, options.receiveBuffer);
        prepareFamily(fd.get());
        if (bindTo(fd.get(), at)) return fd;
    }
    error = lastError();
    return {};
}

Fd openV4(const UdpSocket::Options &options, const Address &at, int &error)
{
    return boundSocket(AF_INET, options, socketAddress(at), error, [&](Handle fd) {
        const int on = 1;
        if (options.broadcast) setOption(fd, SOL_SOCKET, SO_BROADCAST, on);
        if (options.arrival) setOption(fd, IPPROTO_IP, IP_PKTINFO, on);
        setOption(fd, IPPROTO_IP, IP_MULTICAST_TTL, static_cast<MulticastByte>(options.multicastTtl));
        if (!at.ip) return;
        in_addr card{};
        card.s_addr = htonl(at.ip);
        setOption(fd, IPPROTO_IP, IP_MULTICAST_IF, card);
    });
}

Fd openV6(const UdpSocket::Options &options, const Address::V6 &at, std::uint16_t port, int &error)
{
    return boundSocket(AF_INET6, options, socketAddress(at, port), error, [&](Handle fd) {
        const int on = 1, hops = options.multicastTtl;
        setOption(fd, IPPROTO_IPV6, IPV6_V6ONLY, on); // IPv4 has its own
        setOption(fd, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, hops);
        if (at.scope) setOption(fd, IPPROTO_IPV6, IPV6_MULTICAST_IF, at.scope);
    });
}

} // namespace

bool UdpSocket::open(const Options &options, std::string *error)
{
    close();
    const auto fail = [&](const std::string &why) {
        if (error) *error = why;
        return false;
    };
    const auto failed = [&](int code) {
        m->taken = addressTaken(code);
        return fail(systemError(code));
    };
    m->taken = false;
    const bool every = options.interfaceAddress.empty();
    Address at{0, options.port};
    if (!every && !Address::parse(options.interfaceAddress, options.port, at))
        return fail("Not an IP address: " + options.interfaceAddress);
    if (at.v6 && !options.ipv6) return fail("Not an IPv4 address: " + options.interfaceAddress);
    Address groups = at;
    if (every && !options.groupInterface.empty() && (!Address::parse(options.groupInterface, 0, groups) || groups.v6))
        return fail("Not an IPv4 address: " + options.groupInterface);
    Fd v4, v6;
    int code = 0;
    if (at.v6) {
        v6 = openV6(options, *at.v6, at.port, code);
        if (!v6) return failed(code);
    } else {
        for (int attempt = 0; attempt < kPortAttempts; ++attempt) {
            v4 = openV4(options, at, code);
            if (!v4) return failed(code);
            if (!every || !options.ipv6) break;
            v6 = openV6(options, {}, boundPort(v4.get()), code);
            if (v6 || !addressTaken(code)) break; // not taken: this machine has no IPv6, IPv4 does
            v4.reset();                           // the port the system gave is another program's in IPv6: another one
            if (options.port) break;
        }
        if (!v4) return failed(code);
    }
    m->at = at;
    m->groups = groups;
    m->v4 = std::move(v4);
    m->v6 = std::move(v6);
    const auto watch = [this](Fd State::*which, auto none) {
        if (!((*m).*which)) return;
        m->loop.watch(((*m).*which).get(), [this, which, none, alive = std::weak_ptr<State>(m)](bool readable, bool) {
            if (!readable) return;
            std::vector<std::uint8_t> data(65536);
            for (int i = 0; i < 256; ++i) { // bounded: the timers of the loop have their turn under a flood
                const auto state = alive.lock();
                if (!state || !((*state).*which)) return; // `received` closed or destroyed the socket
                auto from = none;
                std::uint32_t card = 0;
                const long n = receiveDatagram(((*state).*which).get(), data.data(), data.size(), from, card);
                if (n < 0) return;
                state->arrival = card;
                // A copy: the handler may replace itself, or destroy what holds it
                if (const auto tell = received) tell(data.data(), std::size_t(n), addressOf(from));
            }
        });
    };
    watch(&State::v4, sockaddr_in{});
    watch(&State::v6, sockaddr_in6{});
    return true;
}

std::uint32_t UdpSocket::arrivedOn() const
{
    return m->arrival;
}

Address UdpSocket::local() const
{
    if (!isOpen()) return {};
    Address a = m->at;
    a.port = boundPort(m->any());
    return a;
}

namespace {
bool membership(Handle fd, bool join, const Address &group, const Address &card)
{
    if (!group.v6) {
        ip_mreq request{};
        request.imr_multiaddr.s_addr = htonl(group.ip);
        request.imr_interface.s_addr = htonl(card.ip);
        return setOption(fd, IPPROTO_IP, join ? IP_ADD_MEMBERSHIP : IP_DROP_MEMBERSHIP, request);
    }
    ipv6_mreq request{};
    std::memcpy(&request.ipv6mr_multiaddr, group.v6->bytes.data(), group.v6->bytes.size());
    request.ipv6mr_interface = group.v6->scope ? group.v6->scope : card.v6 ? card.v6->scope : 0;
    return setOption(fd, IPPROTO_IPV6, join ? IPV6_JOIN_GROUP : IPV6_LEAVE_GROUP, request);
}
} // namespace

bool UdpSocket::join(const std::string &group, std::string *error)
{
    Address a;
    if (Address::parse(group, 0, a))
        if (const Fd &fd = a.v6 ? m->v6 : m->v4; fd && membership(fd.get(), true, a, m->groups)) return true;
    if (error) *error = "Cannot join " + group;
    return false;
}

bool UdpSocket::leave(const std::string &group)
{
    Address a;
    if (!Address::parse(group, 0, a)) return false;
    const Fd &fd = a.v6 ? m->v6 : m->v4;
    return fd && membership(fd.get(), false, a, m->groups);
}

bool UdpSocket::send(const std::uint8_t *data, std::size_t size, const Address &to, std::string *error)
{
    const auto fail = [&](const std::string &why) {
        if (error) *error = why;
        return false;
    };
    if (!isOpen()) return fail("The socket is not open");
    const Fd &fd = to.v6 ? m->v6 : m->v4;
    if (!fd) return fail(to.v6 ? "This socket has no IPv6" : "This socket has no IPv4");
    const bool sent = to.v6 ? sendDatagram(fd.get(), data, size, socketAddress(*to.v6, to.port))
                            : sendDatagram(fd.get(), data, size, socketAddress(to));
    return sent || fail(systemError());
}

} // namespace pxs::core::net
