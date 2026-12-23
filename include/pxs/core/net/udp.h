#pragma once
// A UDP socket on a Loop, for a protocol that pxs-core encodes and the application carries: DMX (net/dmx_sender.h), OSC to another
// program, anything of its own. IPv4, never blocking: a datagram the system does not take now is refused, not kept.
#include <pxs/core/net/loop.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace pxs::core::net {

struct Address {
    std::uint32_t ip = 0; // host order
    std::uint16_t port = 0;
    static bool parse(const std::string &ipv4, std::uint16_t port, Address &out); // numeric ("192.168.1.20"); false: it is none
    std::string text() const;                                                     // "192.168.1.20:6454"
    bool operator==(const Address &) const = default;
};

class UdpSocket {
public:
    struct Options {
        std::string interfaceAddress; // the local IPv4 address (a network card); empty: every one
        std::uint16_t port = 0;       // 0: any free one
        bool shared = false;          // other programs may listen on the port too (the DMX ports); else it is ours alone
        bool broadcast = false;       // may send to a broadcast address
        int multicastTtl = 1;         // how many networks a multicast crosses (1: this one)
    };

    explicit UdpSocket(Loop &loop);
    ~UdpSocket();
    UdpSocket(const UdpSocket &) = delete;
    UdpSocket &operator=(const UdpSocket &) = delete;

    bool open(const Options &options, std::string *error = nullptr); // closes what was open first
    void close();
    bool isOpen() const;
    Address local() const;
    bool join(const std::string &group, std::string *error = nullptr); // a multicast group, on the interface it was opened on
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
