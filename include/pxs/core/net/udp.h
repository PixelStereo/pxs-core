#pragma once
// A UDP socket on a Loop, for a protocol that pxs-core encodes and the application carries: DMX (net/dmx_sender.h), OSC to another
// program, anything of its own. IPv4 and IPv6, never blocking: a datagram the system does not take now is refused, not kept.
#include <pxs/core/net/loop.h>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace pxs::core::net {

struct Address {
    struct V6 {
        std::array<std::uint8_t, 16> bytes{}; // network order
        std::uint32_t scope = 0;              // the network card of a link-local address (fe80::), as the system numbers it; 0: none
        bool operator==(const V6 &) const = default;
    };
    std::uint32_t ip = 0; // IPv4, host order
    std::uint16_t port = 0;
    std::optional<V6> v6 = std::nullopt; // set: an IPv6 address, and `ip` is not used
    // Numeric: "192.168.1.20", "2001:db8::1", "fe80::1%en0", in brackets or not. An IPv4 written as IPv6 (::ffff:192.168.1.20) is the IPv4.
    // False: it is none
    static bool parse(const std::string &text, std::uint16_t port, Address &out);
    std::string text() const; // "192.168.1.20:6454", "[2001:db8::1]:6454"
    bool operator==(const Address &) const = default;
};

class UdpSocket {
public:
    struct Options {
        std::string interfaceAddress{}; // the local address (a network card), whose family is then the socket's; empty: every one
        std::uint16_t port = 0;       // 0: any free one
        bool ipv6 = true;             // on every card: IPv6 too, on the same port, when this machine has it. False: IPv4 alone
        bool shared = false;          // other programs may listen on the port too (the DMX ports); else it is ours alone
        bool arrival = false;         // arrivedOn() says the card of each datagram (IPv4)
        std::string groupInterface{}; // opened on every card: the one its IPv4 groups are joined on; empty: the system's choice
        int receiveBuffer = 0;        // bytes the system keeps for it; 0: its choice
        bool broadcast = false;       // may send to a broadcast address
        int multicastTtl = 1;         // how many networks a multicast crosses (1: this one)
    };

    explicit UdpSocket(Loop &loop);
    ~UdpSocket();
    UdpSocket(const UdpSocket &) = delete;
    UdpSocket &operator=(const UdpSocket &) = delete;

    bool open(const Options &options, std::string *error = nullptr); // closes what was open first
    bool portTaken() const; // the last open() failed for that: another program has the port
    void close();
    bool isOpen() const;
    Address local() const;
    std::uint32_t arrivedOn() const; // while `received` is told a datagram: the system's number for its card; 0: not known
    // A multicast group, on the interface it was opened on (IPv6: the card the group names, "ff02::1%en0", else the system's choice)
    bool join(const std::string &group, std::string *error = nullptr);
    bool leave(const std::string &group);
    bool send(const std::uint8_t *data, std::size_t size, const Address &to, std::string *error = nullptr);
    bool send(const std::vector<std::uint8_t> &data, const Address &to, std::string *error = nullptr)
    {
        return send(data.data(), data.size(), to, error);
    }

    // Each datagram that comes in, on the loop's thread. It may close or destroy the socket
    std::function<void(const std::uint8_t *data, std::size_t size, const Address &from)> received;

private:
    struct State;
    std::shared_ptr<State> m;
};

} // namespace pxs::core::net
