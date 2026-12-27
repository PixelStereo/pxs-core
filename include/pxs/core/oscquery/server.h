#pragma once
// An OSCQuery server without its sockets: what it reads from a TCP connection and writes back (HTTP, then the WebSocket of the
// same port: LISTEN / IGNORE, binary OSC packets both ways), what its clients are told when the address space changes
// (PATH_ADDED, PATH_REMOVED, PATH_CHANGED), and where the OSC feedback goes. The transport is the application's: pxs-core::net
// (POSIX sockets) or the application's own. What the HTTP answers say is core::answerRequest's.
#include <pxs/core/oscquery/answer.h>
#include <pxs/core/tree/model.h>
#include <pxs/core/websocket/frame.h>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::core::oscquery {

using Bytes = std::vector<std::uint8_t>;

constexpr std::size_t kMaxRequestBytes = std::size_t{16} * 1024; // the headers of a request
constexpr std::uint64_t kMaxFrame = 1 << 20;        // a WebSocket frame from a client
constexpr std::size_t kMaxWebSockets = 32;
constexpr std::size_t kMaxBacklog = 1 << 20;        // what a WebSocket client may be behind before it misses a frame
constexpr std::size_t kMaxListening = 4096;         // addresses one client listens to
constexpr std::size_t kMaxConnections = 128;        // open connections, HTTP and WebSocket
constexpr int kHeaderMs = 10000;                    // a request that has not said what it wants by then is dropped
constexpr int kPingMs = 10000;                      // how often a WebSocket client is asked whether it is there
constexpr int kMaxUnanswered = 3;                   // one that neither said nor read anything since that many pings is dropped

struct ServerSettings {
    ServerInfo info;
    bool cors = true;                       // a web page of another site may read the answers
    // This machine's addresses, as text: pages served by it may open a WebSocket. Asked at each upgrade.
    std::function<std::vector<std::string>()> ownAddresses;
    std::function<void()> beforeAnswer;     // called before reading a tree the application materializes on demand
};

// HOST_INFO's EXTENSIONS of a server with the WebSocket: LISTEN and the PATH_ notices
std::string serviceExtensionsJson();

// The HTTP answer to a request line's method and target
HttpAnswer answer(const tree::Tree &tree, const ServerSettings &settings, std::string_view method, std::string_view target);
std::string httpResponse(const HttpAnswer &answer, bool cors, bool head);

// One TCP connection
class ServerConnection {
public:
    struct Input {
        Bytes send;                  // to write, in order, before closing
        bool close = false;
        bool upgraded = false;       // it just became a WebSocket
        std::vector<Bytes> packets;  // the OSC packets of its binary frames
    };
    // What was read. `mayUpgrade`: fewer than kMaxWebSockets are open.
    Input receive(const std::uint8_t *data, std::size_t size, const tree::Tree &tree, const ServerSettings &settings, bool mayUpgrade);
    bool websocket() const { return m_websocket; }
    bool listening(const std::string &address) const { return m_listening.count(address) > 0; }

private:
    friend struct Subscriptions;
    void command(std::string_view json);
    Bytes m_buffer;
    bool m_websocket = false, m_closed = false;
    std::map<std::string, Bytes> m_listening; // address and last sampled frame sent
};

// For an application whose values change outside the Tree's observers: samples what each client listens to and writes the
// values that changed (the first time, the current one). Returns the addresses sent to at least one client.
struct Peer {
    ServerConnection *connection = nullptr;
    std::function<std::size_t()> backlog;          // bytes not yet written
    std::function<bool(const Bytes &frame)> write; // false: not taken (said again at the next sample)
};
std::vector<std::string> pollSubscriptions(const tree::Tree &tree, std::vector<Peer> &peers);

// What a client that listens to a node's address is sent: the message a parameter says it holds, or the signal as it was fired.
// Nothing for a container or an action.
std::optional<osc::Message> changeMessage(const tree::Node &node, const ValueList &args);

// The changes of the structure of the last moments (50 ms is what a server waits), said at once: a layer made of dozens of
// nodes is one message
class PathChanges {
public:
    void note(const std::string &path, tree::Tree::Change change) { m_pending.emplace_back(path, change); }
    bool empty() const { return m_pending.empty(); }
    void clear() { m_pending.clear(); }
    // The JSON texts to send to every WebSocket client
    std::vector<std::string> take(const tree::Tree &tree);

    static constexpr std::size_t kMostMessages = 64; // beyond: one PATH_CHANGED

private:
    std::vector<std::pair<std::string, tree::Tree::Change>> m_pending;
};

// Where the OSC an application says goes: to its targets, and to whoever wrote to it. A signal goes to the targets only (a
// stream: nobody gets it by merely writing a parameter).
template <class Endpoint> class Destinations {
public:
    static constexpr std::size_t kMaxLearned = 256;
    void addTarget(const Endpoint &e)
    {
        if (!has(m_targets, e)) m_targets.push_back(e);
    }
    void setTargets(std::vector<Endpoint> targets) { m_targets = std::move(targets); }
    void clearTargets() { m_targets.clear(); }
    void setLearnSenders(bool on)
    {
        m_learn = on;
        if (!on) m_learned.clear();
    }
    void heard(const Endpoint &from)
    {
        if (!m_learn || has(m_learned, from)) return;
        if (m_learned.size() >= kMaxLearned) m_learned.erase(m_learned.begin()); // the oldest one is forgotten
        m_learned.push_back(from);
    }
    void clearLearned() { m_learned.clear(); }
    template <class Send> void each(bool signal, Send send) const
    {
        for (const Endpoint &e : m_targets) send(e);
        if (signal) return;
        for (const Endpoint &e : m_learned)
            if (!has(m_targets, e)) send(e);
    }

private:
    static bool has(const std::vector<Endpoint> &list, const Endpoint &e)
    {
        for (const Endpoint &x : list)
            if (x == e) return true;
        return false;
    }
    std::vector<Endpoint> m_targets, m_learned;
    bool m_learn = true;
};

} // namespace pxs::core::oscquery
