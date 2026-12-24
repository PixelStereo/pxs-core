#pragma once
// The few socket calls pxs-core::net needs, in one place: POSIX sockets, or Winsock on Windows
#include <pxs/core/net/loop.h>
#include <pxs/core/net/udp.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/types.h>
#include <unistd.h>

#include <cerrno>
#endif

#include <cstdint>
#include <cstring>
#include <string>
#include <system_error>
#include <vector>

namespace pxs::core::net {

#ifdef _WIN32
using PollEntry = WSAPOLLFD;
using Length = int; // of an address
using MulticastByte = DWORD;
constexpr int kShutdownSend = SD_SEND;
#else
using PollEntry = pollfd;
using Length = socklen_t;
using MulticastByte = unsigned char;
constexpr int kShutdownSend = SHUT_WR;
#endif

constexpr Handle kNoHandle = static_cast<Handle>(-1);

// Winsock wants to be started before any call; nothing to do elsewhere
inline void startNetwork()
{
#ifdef _WIN32
    static const bool started = [] {
        WSADATA data;
        return ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    (void)started;
#endif
}

// -- The last error ------------------------------------------------------
inline int lastError()
{
#ifdef _WIN32
    return ::WSAGetLastError();
#else
    return errno;
#endif
}

inline std::string systemError(int code) { return std::system_category().message(code); }
inline std::string systemError() { return systemError(lastError()); }

// Nothing to do now: try again when poll() says so
inline bool wouldBlock(int code)
{
#ifdef _WIN32
    return code == WSAEWOULDBLOCK || code == WSAEINTR;
#else
    return code == EAGAIN || code == EWOULDBLOCK || code == EINTR;
#endif
}

inline bool connectPending(int code)
{
#ifdef _WIN32
    return code == WSAEWOULDBLOCK || code == WSAEINPROGRESS;
#else
    return code == EINPROGRESS;
#endif
}

inline bool notConnectedYet(int code)
{
#ifdef _WIN32
    return code == WSAENOTCONN;
#else
    return code == ENOTCONN;
#endif
}

// The port is taken (Windows also says "access denied" of a port another socket holds for itself)
inline bool addressTaken(int code)
{
#ifdef _WIN32
    return code == WSAEADDRINUSE || code == WSAEACCES;
#else
    return code == EADDRINUSE;
#endif
}

// -- Sockets -------------------------------------------------------------
inline void closeHandle(Handle h)
{
#ifdef _WIN32
    ::closesocket(h);
#else
    ::close(h);
#endif
}

// A socket closed with its owner
class Fd {
public:
    Fd() = default;
    explicit Fd(Handle fd) : m_fd(fd) {}
    Fd(Fd &&o) noexcept : m_fd(o.m_fd) { o.m_fd = kNoHandle; }
    Fd &operator=(Fd &&o) noexcept
    {
        if (this != &o) {
            reset();
            m_fd = o.m_fd;
            o.m_fd = kNoHandle;
        }
        return *this;
    }
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    ~Fd() { reset(); }
    Handle get() const { return m_fd; }
    explicit operator bool() const { return m_fd != kNoHandle; }
    void reset()
    {
        if (m_fd != kNoHandle) closeHandle(m_fd);
        m_fd = kNoHandle;
    }

private:
    Handle m_fd = kNoHandle;
};

template <class T> bool setOption(Handle h, int level, int name, const T &value)
{
    return ::setsockopt(h, level, name, reinterpret_cast<const char *>(&value), static_cast<Length>(sizeof value)) == 0;
}

// Non-blocking, not inherited by a program started, and no signal for a connection closed under a write
inline void prepare(Handle h)
{
#ifdef _WIN32
    u_long on = 1;
    ::ioctlsocket(h, FIONBIO, &on);
    ::SetHandleInformation(reinterpret_cast<HANDLE>(h), HANDLE_FLAG_INHERIT, 0);
#else
    ::fcntl(h, F_SETFL, ::fcntl(h, F_GETFL, 0) | O_NONBLOCK);
    ::fcntl(h, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
    const int on = 1;
    setOption(h, SOL_SOCKET, SO_NOSIGPIPE, on);
#endif
#endif
}

inline Fd makeSocket(int family, int type)
{
    startNetwork();
    Fd fd(::socket(family, type, 0));
    if (!fd) return fd;
    prepare(fd.get());
#ifdef _WIN32
    if (type == SOCK_DGRAM) { // Windows fails the next read after a datagram sent to a closed port (SIO_UDP_CONNRESET)
        BOOL report = FALSE;
        DWORD done = 0;
        ::WSAIoctl(fd.get(), _WSAIOW(IOC_VENDOR, 12), &report, sizeof report, nullptr, 0, &done, nullptr, nullptr);
    }
#endif
    return fd;
}

inline Fd acceptFrom(Handle listener)
{
    Fd fd(::accept(listener, nullptr, nullptr));
    if (fd) prepare(fd.get());
    return fd;
}

// A listening port: taken by a restart at once, and by no second program while it is in use
inline void claimPort(Handle h)
{
    const int on = 1;
#ifdef _WIN32
    setOption(h, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, on); // SO_REUSEADDR there would let another program take a port in use
#else
    setOption(h, SOL_SOCKET, SO_REUSEADDR, on);
#endif
}

inline sockaddr_in ipv4(std::uint32_t address, std::uint16_t port)
{
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(address);
    return a;
}

inline sockaddr_in socketAddress(const Address &a) { return ipv4(a.ip, a.port); }
inline sockaddr_in6 socketAddress(const Address::V6 &v6, std::uint16_t port)
{
    sockaddr_in6 a{};
    a.sin6_family = AF_INET6;
    a.sin6_port = htons(port);
    a.sin6_scope_id = v6.scope;
    std::memcpy(&a.sin6_addr, v6.bytes.data(), v6.bytes.size());
    return a;
}

inline Address addressOf(const sockaddr_in &a) { return {ntohl(a.sin_addr.s_addr), ntohs(a.sin_port)}; }
inline Address addressOf(const sockaddr_in6 &a)
{
    Address out{0, ntohs(a.sin6_port), Address::V6{}};
    std::memcpy(out.v6->bytes.data(), &a.sin6_addr, out.v6->bytes.size());
    out.v6->scope = a.sin6_scope_id;
    if (!IN6_IS_ADDR_V4MAPPED(&a.sin6_addr)) return out;
    const auto &b = out.v6->bytes;
    return {std::uint32_t(b[12]) << 24 | std::uint32_t(b[13]) << 16 | std::uint32_t(b[14]) << 8 | b[15], out.port};
}
// `use` with the system's address of this one, of its family
template <class Use> auto withSocketAddress(const Address &a, const Use &use) { return a.v6 ? use(socketAddress(*a.v6, a.port)) : use(socketAddress(a)); }

template <class T> const sockaddr *generic(const T &a) { return reinterpret_cast<const sockaddr *>(&a); }
template <class T> sockaddr *generic(T &a) { return reinterpret_cast<sockaddr *>(&a); }

template <class T> bool bindTo(Handle h, const T &a) { return ::bind(h, generic(a), static_cast<Length>(sizeof a)) == 0; }

inline std::uint16_t boundPort(Handle h)
{
    sockaddr_storage a{};
    Length n = sizeof a;
    if (::getsockname(h, generic(a), &n) != 0) return 0;
    if (a.ss_family == AF_INET6) return ntohs(reinterpret_cast<const sockaddr_in6 &>(a).sin6_port);
    return ntohs(reinterpret_cast<const sockaddr_in &>(a).sin_port);
}

// -- Reading and writing: the bytes moved, or -1 (see lastError()) -------
inline long sendSome(Handle h, const void *data, std::size_t size)
{
#if defined(_WIN32)
    return ::send(h, static_cast<const char *>(data), static_cast<int>(size), 0);
#elif defined(MSG_NOSIGNAL)
    return static_cast<long>(::send(h, data, size, MSG_NOSIGNAL));
#else
    return static_cast<long>(::send(h, data, size, 0));
#endif
}

inline long receiveSome(Handle h, void *data, std::size_t size)
{
#ifdef _WIN32
    return ::recv(h, static_cast<char *>(data), static_cast<int>(size), 0);
#else
    return static_cast<long>(::recv(h, data, size, 0));
#endif
}

template <class T> bool sendDatagram(Handle h, const void *data, std::size_t size, const T &to) // sockaddr_in or sockaddr_in6
{
#ifdef _WIN32
    return ::sendto(h, static_cast<const char *>(data), static_cast<int>(size), 0, generic(to), sizeof to) >= 0;
#else
    return ::sendto(h, data, size, 0, generic(to), sizeof to) >= 0;
#endif
}

template <class T> long receiveDatagram(Handle h, void *data, std::size_t size, T &from)
{
    Length n = sizeof from;
#ifdef _WIN32
    return ::recvfrom(h, static_cast<char *>(data), static_cast<int>(size), 0, generic(from), &n);
#else
    return static_cast<long>(::recvfrom(h, data, size, 0, generic(from), &n));
#endif
}

// And the card it came by (its number; 0: the socket does not ask with IP_PKTINFO, or IPv6)
template <class T> long receiveDatagram(Handle h, void *data, std::size_t size, T &from, std::uint32_t &card)
{
    card = 0;
#ifdef _WIN32
    static const LPFN_WSARECVMSG receive = [h] {
        GUID id = WSAID_WSARECVMSG;
        LPFN_WSARECVMSG found = nullptr;
        DWORD done = 0;
        ::WSAIoctl(h, SIO_GET_EXTENSION_FUNCTION_POINTER, &id, sizeof id, &found, sizeof found, &done, nullptr, nullptr);
        return found;
    }();
    if (!receive) return receiveDatagram(h, data, size, from);
    alignas(WSACMSGHDR) char control[256];
    WSABUF buffer{static_cast<ULONG>(size), static_cast<char *>(data)};
    WSAMSG message{};
    message.name = generic(from);
    message.namelen = sizeof from;
    message.lpBuffers = &buffer;
    message.dwBufferCount = 1;
    message.Control = {static_cast<ULONG>(sizeof control), control};
    DWORD read = 0;
    if (receive(h, &message, &read, nullptr, nullptr) != 0) return -1;
    for (WSACMSGHDR *c = WSA_CMSG_FIRSTHDR(&message); c; c = WSA_CMSG_NXTHDR(&message, c))
        if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO) {
            IN_PKTINFO info{};
            std::memcpy(&info, WSA_CMSG_DATA(c), sizeof info);
            card = info.ipi_ifindex;
        }
    return static_cast<long>(read);
#else
    alignas(cmsghdr) char control[256];
    iovec buffer{data, size};
    msghdr message{};
    message.msg_name = &from;
    message.msg_namelen = sizeof from;
    message.msg_iov = &buffer;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof control;
    const long read = static_cast<long>(::recvmsg(h, &message, 0));
    if (read < 0) return read;
    for (cmsghdr *c = CMSG_FIRSTHDR(&message); c; c = CMSG_NXTHDR(&message, c))
        if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO) {
            in_pktinfo info{};
            std::memcpy(&info, CMSG_DATA(c), sizeof info);
            card = static_cast<std::uint32_t>(info.ipi_ifindex);
        }
    return read;
#endif
}

inline int pollSockets(std::vector<PollEntry> &entries, int waitMs)
{
#ifdef _WIN32
    return ::WSAPoll(entries.data(), static_cast<ULONG>(entries.size()), waitMs);
#else
    return ::poll(entries.data(), static_cast<nfds_t>(entries.size()), waitMs);
#endif
}

// Writes what the socket takes now and keeps the rest; false: the connection is lost
inline bool drain(Handle h, std::vector<std::uint8_t> &out)
{
    std::size_t sent = 0;
    while (sent < out.size()) {
        const long n = sendSome(h, out.data() + sent, out.size() - sent);
        if (n > 0) {
            sent += static_cast<std::size_t>(n);
            continue;
        }
        const int error = lastError();
        if (n < 0 && (wouldBlock(error) || notConnectedYet(error))) break;
        return false;
    }
    out.erase(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(sent));
    return true;
}

} // namespace pxs::core::net
