#include <pxs/core/net/udp.h>

#include "socket.h"

namespace pxs::core::net {

bool Address::parse(const std::string &ipv4Text, std::uint16_t port, Address &out)
{
    in_addr a{};
    if (::inet_pton(AF_INET, ipv4Text.c_str(), &a) != 1) return false;
    out = {ntohl(a.s_addr), port};
    return true;
}

std::string Address::text() const
{
    std::string s;
    for (int shift = 24; shift >= 0; shift -= 8) s += std::to_string((ip >> shift) & 0xff) + (shift ? "." : ":");
    return s + std::to_string(port);
}

struct UdpSocket::State {
    Loop &loop;
    Fd fd;
    std::uint32_t interfaceIp = 0;
    explicit State(Loop &l) : loop(l) {}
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
    return bool(m->fd);
}

void UdpSocket::close()
{
    if (!m->fd) return;
    m->loop.unwatch(m->fd.get());
    m->fd.reset();
}

bool UdpSocket::open(const Options &options, std::string *error)
{
    close();
    const auto fail = [&](const std::string &why) {
        if (error) *error = why;
        return false;
    };
    Address at{0, options.port};
    if (!options.interfaceAddress.empty() && !Address::parse(options.interfaceAddress, options.port, at))
        return fail("Not an IPv4 address: " + options.interfaceAddress);
    Fd fd = makeSocket(AF_INET, SOCK_DGRAM);
    if (!fd) return fail(systemError());
    const int on = 1;
    if (options.shared) {
        setOption(fd.get(), SOL_SOCKET, SO_REUSEADDR, on);
#ifdef SO_REUSEPORT
        setOption(fd.get(), SOL_SOCKET, SO_REUSEPORT, on);
#endif
    }
    if (options.broadcast) setOption(fd.get(), SOL_SOCKET, SO_BROADCAST, on);
    setOption(fd.get(), IPPROTO_IP, IP_MULTICAST_TTL, static_cast<MulticastByte>(options.multicastTtl));
    if (at.ip) {
        in_addr card{};
        card.s_addr = htonl(at.ip);
        setOption(fd.get(), IPPROTO_IP, IP_MULTICAST_IF, card);
    }
    if (!bindTo(fd.get(), ipv4(at.ip, at.port))) return fail(systemError());
    m->fd = std::move(fd);
    m->interfaceIp = at.ip;
    m->loop.watch(m->fd.get(), [this, alive = std::weak_ptr<State>(m)](bool readable, bool) {
        if (!readable) return;
        std::vector<std::uint8_t> data(65536);
        for (int i = 0; i < 256; ++i) { // bounded: the timers of the loop have their turn under a flood
            const auto state = alive.lock();
            if (!state || !state->fd) return; // `received` closed or destroyed the socket
            sockaddr_in from{};
            const long n = receiveDatagram(state->fd.get(), data.data(), data.size(), from);
            if (n < 0) return;
            // A copy: the handler may replace itself, or destroy what holds it
            if (const auto tell = received) tell(data.data(), std::size_t(n), {ntohl(from.sin_addr.s_addr), ntohs(from.sin_port)});
        }
    });
    return true;
}

Address UdpSocket::local() const
{
    return isOpen() ? Address{m->interfaceIp, boundPort(m->fd.get())} : Address{};
}

namespace {
bool membership(Handle fd, int option, const std::string &group, std::uint32_t card)
{
    Address a;
    if (!Address::parse(group, 0, a)) return false;
    ip_mreq request{};
    request.imr_multiaddr.s_addr = htonl(a.ip);
    request.imr_interface.s_addr = htonl(card);
    return setOption(fd, IPPROTO_IP, option, request);
}
} // namespace

bool UdpSocket::join(const std::string &group, std::string *error)
{
    if (isOpen() && membership(m->fd.get(), IP_ADD_MEMBERSHIP, group, m->interfaceIp)) return true;
    if (error) *error = "Cannot join " + group;
    return false;
}

bool UdpSocket::leave(const std::string &group)
{
    return isOpen() && membership(m->fd.get(), IP_DROP_MEMBERSHIP, group, m->interfaceIp);
}

bool UdpSocket::send(const std::uint8_t *data, std::size_t size, const Address &to, std::string *error)
{
    if (!isOpen()) {
        if (error) *error = "The socket is not open";
        return false;
    }
    if (sendDatagram(m->fd.get(), data, size, ipv4(to.ip, to.port))) return true;
    if (error) *error = systemError();
    return false;
}

} // namespace pxs::core::net
