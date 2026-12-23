#pragma once
// mDNS on the network: announcing an application's services and finding OSCQuery devices (pxs-core::mdns over UDP 5353).
#include <pxs/core/mdns/mdns.h>
#include <pxs/core/net/loop.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace pxs::core::net {

// The IPv4 addresses of this machine's running interfaces (host order), the loopback left out
std::vector<std::uint32_t> localAddresses();
std::string localHostName();
// The broadcast address of the network that local address is on; 255.255.255.255 for 0 or an address this machine does not have
std::uint32_t broadcastAddress(std::uint32_t local);

using Log = std::function<void(const std::string &)>;

// Its name is asked for before it is announced, about a second: when another service of the network has it, it is announced as "name
// (machine)". Asked for and announced again when a network card comes or goes
class Announcer {
public:
    explicit Announcer(Loop &loop);
    ~Announcer();
    bool start(const std::string &instance, const std::vector<mdns::Service> &services); // false: the port cannot be used
    void stop(); // says goodbye
    bool running() const;
    Log log;

private:
    struct State;
    std::unique_ptr<State> m_state;
};

// Asks again at once when a network card comes or goes. What an Announcer of this program announces is found too, marked `own`: an
// application that lists the devices of the network leaves itself out by it, not by its name, which may have become another
class Discovery {
public:
    explicit Discovery(Loop &loop);
    ~Discovery();
    bool start(const std::string &serviceType = "_oscjson._tcp"); // asks now and every few seconds
    void stop();
    std::vector<mdns::Device> devices() const;
    std::function<void(const mdns::Device &)> found, lost; // on the loop's thread
    Log log;

private:
    struct State;
    std::unique_ptr<State> m_state;
};

} // namespace pxs::core::net
