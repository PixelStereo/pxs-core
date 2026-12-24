// Inside pxs-core only: the network cards of this machine.
#pragma once

#include <cstdint>
#include <vector>

namespace pxs::core::net {

struct Interface {
    std::uint32_t address = 0, netmask = 0; // IPv4, host order
    std::uint32_t index = 0;                // the system's number for the card; 0: not known
    bool operator==(const Interface &) const = default;
};

// The running cards; `multicastOnly`: those that can multicast, the loopback among them, else all but the loopback. A variable: a test
// plugs and unplugs cards of its own
using InterfaceList = std::vector<Interface> (*)(bool multicastOnly);
extern InterfaceList listInterfaces;

} // namespace pxs::core::net
