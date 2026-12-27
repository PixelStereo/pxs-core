#pragma once
// What an application needs to be reachable like every other Pixel Stereo application: an OSC port (UDP) that applies what it
// receives to the tree, the OSCQuery side on a TCP port (HTTP and the WebSocket) and the announcement on the network (mDNS).
// What the application says goes back over UDP (Tree::setOutput): a parameter that changed to the senders that wrote and to the
// targets, a signal to the targets only. Use the tree on its owner thread. Other threads post commands
// to that thread using Loop::poster().
#include <pxs/core/net/discovery.h>
#include <pxs/core/oscquery/server.h>

#include <functional>
#include <memory>
#include <string>

namespace pxs::core::net {

struct ServiceOptions {
    std::uint16_t oscPort = 0, httpPort = 0; // 0: any free port; a taken one falls back to a free one
    bool announce = true;
    bool localOnly = false; // bound to the loopback, nothing announced, no page of another site may read
    bool learnSenders = true;
    // The interface both sockets are bound to: a numeric IPv4 address, empty for every one (localOnly wins). A port that cannot be opened
    // there is an error, not a fallback to another interface.
    std::string bindAddress;
    // HOST_INFO: the EXTENSIONS object (empty: what this service supports, LISTEN and the PATH_ notices), and the members added to it
    // next to NAME and OSC_PORT, as the text of a JSON object (empty: WS_PORT, the port of the HTTP side)
    std::string extensionsJson, moreJson;
    // A tablet asleep or a tab put aside keeps its WebSocket and one of the places: a client is asked this often whether it is there (a ping),
    // and is dropped after oscquery::kMaxUnanswered of them without a word. 0: never asked
    int pingMs = oscquery::kPingMs;
};

class OscService {
public:
    OscService(Loop &loop, tree::Tree &tree, std::string name);
    ~OscService();
    bool start(const ServiceOptions &options = {});
    void stop();
    bool running() const;
    std::uint16_t oscPort() const;
    std::uint16_t httpPort() const;
    // Where the signals go (and the feedback too): a numeric address, IPv4 or IPv6. False: it is none.
    bool addTarget(const std::string &address, std::uint16_t port);
    void clearTargets();
    std::size_t webSocketCount() const;
    // For values that change outside the tree's observers: what is listened to is sampled and sent when it changed
    std::vector<std::string> pollSubscriptions();
    // Called before reading a tree the application materializes on demand
    void setBeforeAnswer(std::function<void()> refresh);

    std::function<void(const osc::Message &, int accepted)> received; // after it was applied to the tree
    // The same for a module between the service and the application, which keeps `received` to itself. Before start()
    void addReceiver(std::function<void(const osc::Message &, int accepted)> receiver);
    Log log;

private:
    struct State;
    std::unique_ptr<State> m_state;
};

} // namespace pxs::core::net
