#pragma once
// A DMX output of an application: its settings, checked and saved. Modelled on what lighting consoles and QLC+ offer: unicast or the
// protocol's group (Art-Net's broadcast, sACN's multicast), the network card, a port, a rate, an sACN priority and source name, full or
// partial frames. No socket: net::DmxSender streams it.
//
// Universes have the protocol's own numbers everywhere: Art-Net's 15-bit port address from 0, sACN's universe from 1.
#include <pxs/core/dmx/frame.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pxs::core::dmx {

enum class Protocol { ArtNet, Sacn };
enum class Delivery { Unicast, Group };
// Full: 512 channels in every packet. Partial: only those handed over, for the receivers that take a short frame
enum class Transmission { Full, Partial };

struct Output {
    static constexpr std::size_t kMaxDestinations = 256;

    std::uint64_t id = 0; // the application's: the levels are addressed to it (a device::Endpoint's id)
    std::string name;
    bool enabled = true;
    Protocol protocol = Protocol::ArtNet;
    Delivery delivery = Delivery::Group;
    std::vector<std::string> destinations; // Unicast: IPv4 addresses
    std::string interfaceAddress;          // the local IPv4 address to send from (a network card); empty: the system's choice
    int port = 0;                          // 0: the protocol's
    double rate = 40;                      // frames a second and a universe, 1 to maxRate()
    int priority = 100;                    // sACN, 0..200
    std::string sourceName = "pxs";        // sACN
    Transmission transmission = Transmission::Full;

    bool sacn() const { return protocol == Protocol::Sacn; }
    int effectivePort() const { return port > 0 ? port : sacn() ? kSacnPort : kArtNetPort; }
    double maxRate() const { return sacn() ? 120 : 44; } // Art-Net's limit; sACN has none, LED pixels want more
    std::optional<int> wireUniverse(int universe) const;
    std::string
    universeProblem(int universe) const; // why it never leaves by this output, or empty // none: the protocol has no such universe
    std::string validate() const;                        // why it cannot send, or empty
    bool operator==(const Output &) const = default;
};

std::string toJson(const Output &output);
// What is missing or not of its type takes its default, a number is held in its range; nothing for a text that is not an object
std::optional<Output> outputFromJson(std::string_view json);

// The levels to send: by output and universe (the protocol's number), 512 at most
using Universes = std::map<std::pair<std::uint64_t, int>, Bytes>;

} // namespace pxs::core::dmx
