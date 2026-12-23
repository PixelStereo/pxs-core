#include <optional>
#include <pxs/core/net/server.h>

#include <pxs/core/osc/codec.h>

#include "socket.h"

#include <deque>
#include <map>

namespace pxs::core::net {

namespace {

struct Endpoint {
    std::uint32_t address = 0;
    std::uint16_t port = 0;
    bool operator==(const Endpoint &o) const { return address == o.address && port == o.port; }
};

// TCP on every interface, IPv6 and IPv4 ("localhost" is either), or IPv4 alone (the loopback)
Fd listenOn(std::uint16_t port, bool localOnly, std::optional<std::uint32_t> only, int &error)
{
    const int off = 0;
    for (const int family : {AF_INET6, AF_INET}) {
        if ((localOnly || only) && family == AF_INET6) continue;
        Fd fd = makeSocket(family, SOCK_STREAM);
        if (!fd) continue;
        claimPort(fd.get());
        bool bound = false;
        if (family == AF_INET6) {
            setOption(fd.get(), IPPROTO_IPV6, IPV6_V6ONLY, off); // Windows keeps IPv4 out unless told
            sockaddr_in6 a{};
            a.sin6_family = AF_INET6;
            a.sin6_port = htons(port);
            a.sin6_addr = in6addr_any;
            bound = bindTo(fd.get(), a);
        } else {
            bound = bindTo(fd.get(), ipv4(localOnly ? INADDR_LOOPBACK : only.value_or(0), port));
        }
        if (bound && ::listen(fd.get(), 64) == 0) return fd;
        error = lastError();
        if (addressTaken(error)) break;
    }
    return {};
}

} // namespace

struct OscService::State {
    State(OscService &s, Loop &l, tree::Tree &t, std::string n) : self(s), loop(l), tree(t), name(std::move(n)), announcer(l) {}

    struct Client {
        Fd fd;
        oscquery::ServerConnection protocol;
        oscquery::Bytes out;
        bool closing = false;
        int deadline = 0;
    };

    OscService &self;
    Loop &loop;
    tree::Tree &tree;
    std::string name;
    Announcer announcer;
    oscquery::ServerSettings settings;
    oscquery::Destinations<Endpoint> destinations;
    oscquery::PathChanges changes;
    Fd udp, listener;
    std::uint16_t oscPort = 0, httpPort = 0;
    std::map<int, Client> clients; // by an id of our own: a descriptor's number is given again
    int nextClient = 1;
    int observer = 0;
    int structureObserver = 0;
    int pathTimer = 0;
    std::deque<std::function<void(const osc::Message &, int)>> receivers;
    std::shared_ptr<int> alive; // reset by stop(): what was posted before is dropped
    std::atomic<int> webSockets{0}; // read by the thread that writes: nothing is built when nobody listens

    // Runs on the loop's thread, now when this is it
    template <class F> void onLoop(F f)
    {
        if (loop.onThread()) {
            f();
            return;
        }
        loop.post([f = std::move(f), run = std::weak_ptr<int>(alive)] {
            if (run.lock()) f();
        });
    }

    void countWebSockets()
    {
        int n = 0;
        for (const auto &[id, c] : clients) n += c.protocol.websocket() && !c.closing;
        webSockets = n;
    }

    void drop(int id)
    {
        const auto it = clients.find(id);
        if (it == clients.end()) return;
        loop.cancel(it->second.deadline);
        loop.unwatch(it->second.fd.get());
        clients.erase(it);
        countWebSockets();
    }

    // False: the client is gone
    bool flush(int id)
    {
        const auto it = clients.find(id);
        if (it == clients.end()) return false;
        Client &c = it->second;
        if (!drain(c.fd.get(), c.out) || (c.closing && c.out.empty())) {
            if (c.out.empty()) ::shutdown(c.fd.get(), kShutdownSend);
            drop(id);
            return false;
        }
        loop.wantWrite(c.fd.get(), !c.out.empty());
        return true;
    }

    bool write(int id, const oscquery::Bytes &bytes)
    {
        const auto it = clients.find(id);
        if (it == clients.end()) return false;
        // What stream() and broadcast() skip, a reply must not grow: a peer that asks (a ping, a request) and never reads is dropped, not fed.
        // Nothing to say (a LISTEN, a text frame) is no reply: a slow reader is not dropped for it
        if (!bytes.empty() && it->second.out.size() > oscquery::kMaxBacklog) {
            drop(id);
            return false;
        }
        it->second.out.insert(it->second.out.end(), bytes.begin(), bytes.end());
        return flush(id);
    }

    void accept()
    {
        for (int i = 0; i < 64; ++i) {
            Fd fd = acceptFrom(listener.get());
            if (!fd) return;
            if (clients.size() >= oscquery::kMaxConnections) continue; // a flood must not take the application's memory
            const int id = nextClient++;
            const Handle raw = fd.get();
            Client &c = clients[id];
            c.fd = std::move(fd);
            c.deadline = loop.after(oscquery::kHeaderMs, [this, id] { // one that never finishes its request, or never sends it
                const auto it = clients.find(id);
                if (it != clients.end() && !it->second.protocol.websocket()) drop(id);
            });
            loop.watch(raw, [this, id](bool readable, bool writable) {
                if (writable && !flush(id)) return;
                if (readable) read(id);
            });
        }
    }

    void read(int id)
    {
        std::uint8_t data[4096];
        for (int i = 0; i < 64; ++i) {
            const auto it = clients.find(id);
            if (it == clients.end()) return;
            Client &c = it->second;
            const long n = receiveSome(c.fd.get(), data, sizeof data);
            if (n < 0 && wouldBlock(lastError())) return;
            if (n <= 0) return drop(id);
            if (c.closing) continue;
            auto in = c.protocol.receive(data, static_cast<std::size_t>(n), tree, settings,
                                         static_cast<std::size_t>(webSockets.load()) < oscquery::kMaxWebSockets);
            c.closing = in.close;
            if (in.upgraded) countWebSockets();
            // A closing client is answered last: once its close is written it is gone, with whatever it said before
            if (!in.close && !write(id, in.send)) return;
            for (const auto &packet : in.packets) {
                if (!apply(packet.data(), packet.size(), nullptr)) return;
            }
            if (in.close && !write(id, in.send)) return;
        }
    }

    // False: a handler stopped the service, or destroyed it (nothing of this object may be read any more)
    bool apply(const std::uint8_t *data, std::size_t size, const Endpoint *from)
    {
        std::vector<osc::Message> messages;
        if (!osc::decode(data, size, messages)) return true;
        if (from) destinations.heard(*from); // hears the feedback
        const std::weak_ptr<int> run = alive;
        for (const osc::Message &m : messages) {
            const int accepted = tree.apply(m);
            if (run.expired()) return false;
            if (self.received) self.received(m, accepted);
            if (run.expired()) return false;
            for (std::size_t i = 0; i < receivers.size(); ++i) { // one may add another: a deque keeps the one running in place
                receivers[i](m, accepted);
                if (run.expired()) return false;
            }
        }
        return true;
    }

    void readUdp()
    {
        std::vector<std::uint8_t> data(65536);
        for (int i = 0; i < 256 && udp; ++i) {
            sockaddr_in from{};
            const long size = receiveDatagram(udp.get(), data.data(), data.size(), from);
            if (size < 0) return;
            const Endpoint e{ntohl(from.sin_addr.s_addr), ntohs(from.sin_port)};
            if (!apply(data.data(), static_cast<std::size_t>(size), &e)) return;
        }
    }

    void output(const osc::Message &message)
    {
        if (!udp) return;
        const osc::Bytes packet = osc::encode(message);
        const tree::Node *node = tree.find(message.address);
        destinations.each(node && node->kind() == tree::Kind::Signal, [this, &packet](const Endpoint &e) {
            sendDatagram(udp.get(), packet.data(), packet.size(), ipv4(e.address, e.port));
        });
    }

    void stream(const std::string &address, const oscquery::Bytes &frame)
    {
        std::vector<int> ids;
        for (const auto &[id, c] : clients)
            if (c.protocol.websocket() && !c.closing && c.out.size() <= oscquery::kMaxBacklog && c.protocol.listening(address)) ids.push_back(id);
        for (int id : ids) write(id, frame);
    }

    void broadcast(const std::string &json)
    {
        const oscquery::Bytes frame =
            websocket::encode(websocket::Text, reinterpret_cast<const std::uint8_t *>(json.data()), json.size());
        std::vector<int> ids;
        for (const auto &[id, c] : clients)
            if (c.protocol.websocket() && !c.closing && c.out.size() <= oscquery::kMaxBacklog) ids.push_back(id);
        for (int id : ids) write(id, frame);
    }

    void changed(const tree::Node &node, const ValueList &args) // from any thread
    {
        if (webSockets.load() == 0) return;
        const auto m = oscquery::changeMessage(node, args);
        if (!m) return;
        auto frame = websocket::encode(websocket::Binary, osc::encode(*m));
        onLoop([this, address = m->address, frame = std::move(frame)] { stream(address, frame); });
    }

    void structure(const std::string &path, tree::Tree::Change change) // from any thread
    {
        if (webSockets.load() == 0) return;
        onLoop([this, path, change] {
            changes.note(path, change);
            if (!pathTimer)
                pathTimer = loop.after(50, [this] {
                    pathTimer = 0;
                    for (const std::string &json : changes.take(tree)) broadcast(json);
                });
        });
    }
};

OscService::OscService(Loop &loop, tree::Tree &tree, std::string name)
    : m_state(std::make_unique<State>(*this, loop, tree, std::move(name)))
{
    m_state->announcer.log = [this](const std::string &text) {
        if (log) log(text);
    };
}

OscService::~OscService() { stop(); }

bool OscService::running() const { return bool(m_state->listener); }
std::uint16_t OscService::oscPort() const { return m_state->oscPort; }
std::uint16_t OscService::httpPort() const { return m_state->httpPort; }
std::size_t OscService::webSocketCount() const { return static_cast<std::size_t>(m_state->webSockets.load()); }
void OscService::addReceiver(std::function<void(const osc::Message &, int)> receiver)
{
    m_state->receivers.push_back(std::move(receiver));
}
void OscService::setBeforeAnswer(std::function<void()> refresh) { m_state->settings.beforeAnswer = std::move(refresh); }

bool OscService::start(const ServiceOptions &options)
{
    stop();
    State &s = *m_state;
    const auto say = [this](const std::string &text) {
        if (log) log(text);
    };
    std::optional<std::uint32_t> only; // an interface of its own
    if (!options.bindAddress.empty()) {
        in_addr a{};
        if (::inet_pton(AF_INET, options.bindAddress.c_str(), &a) != 1) {
            say("OSC: '" + options.bindAddress + "' is not an IPv4 address");
            return false;
        }
        only = ntohl(a.s_addr);
    }
    const std::uint32_t where = options.localOnly ? INADDR_LOOPBACK : only.value_or(0);
    const auto bindUdp = [where](std::uint16_t port, int &error) {
        Fd fd = makeSocket(AF_INET, SOCK_DGRAM);
        if (fd && bindTo(fd.get(), ipv4(where, port))) return fd;
        error = lastError();
        return Fd();
    };
    int error = 0;
    s.udp = bindUdp(options.oscPort, error);
    if (!s.udp) {
        say("OSC: cannot listen on UDP port " + std::to_string(options.oscPort) + ": " + systemError(error));
        if (!addressTaken(error)) return false;
        s.udp = bindUdp(0, error);
        if (!s.udp) return false;
        say("OSC: using UDP " + std::to_string(boundPort(s.udp.get())) + " instead");
    }
    s.listener = listenOn(options.httpPort, options.localOnly, only, error);
    if (!s.listener) {
        say("OSCQuery: cannot listen on TCP port " + std::to_string(options.httpPort) + ": " + systemError(error));
        if (options.httpPort && addressTaken(error)) s.listener = listenOn(0, options.localOnly, only, error);
        if (!s.listener) {
            s.udp.reset();
            return false;
        }
    }
    s.oscPort = boundPort(s.udp.get());
    s.httpPort = boundPort(s.listener.get());
    s.alive = std::make_shared<int>(0);
    s.settings.cors = !options.localOnly;
    s.settings.info.name = s.name;
    s.settings.info.oscPort = s.oscPort;
    s.settings.info.extensionsJson = options.extensionsJson.empty() ? oscquery::serviceExtensionsJson() : options.extensionsJson;
    s.settings.info.moreJson = options.moreJson.empty() ? "{\"WS_PORT\":" + std::to_string(s.httpPort) + "}" : options.moreJson;
    s.settings.ownAddresses = [] {
        std::vector<std::string> own;
        for (std::uint32_t a : localAddresses()) own.push_back(mdns::ipv4Text(a));
        return own;
    };
    s.destinations.setLearnSenders(options.learnSenders);

    s.loop.watch(s.udp.get(), [&s](bool readable, bool) {
        if (readable) s.readUdp();
    });
    s.loop.watch(s.listener.get(), [&s](bool readable, bool) {
        if (readable) s.accept();
    });
    s.tree.setOutput([&s](const osc::Message &m) { s.onLoop([&s, m] { s.output(m); }); });
    // A prior observer can stop or destroy this service during the same dispatch.
    const std::weak_ptr<int> run = s.alive;
    s.observer = s.tree.addObserver([&s, run](const tree::Node &n, const ValueList &args) {
        if (!run.expired()) s.changed(n, args);
    });
    s.structureObserver = s.tree.addStructureObserver([&s, run](const std::string &path, tree::Tree::Change change) {
        if (!run.expired()) s.structure(path, change);
    });
    if (options.announce && !options.localOnly)
        s.announcer.start(s.name, {{"_oscjson._tcp", s.httpPort}, {"_osc._udp", s.oscPort}});
    say("OSC on UDP " + std::to_string(s.oscPort) + ", OSCQuery on HTTP " + std::to_string(s.httpPort));
    return true;
}

void OscService::stop()
{
    State &s = *m_state;
    if (!s.listener) return;
    s.announcer.stop();
    s.tree.setOutput(nullptr);
    if (s.observer) s.tree.removeObserver(s.observer);
    s.observer = 0;
    s.tree.removeStructureObserver(s.structureObserver);
    s.structureObserver = 0;
    s.alive.reset();
    s.loop.cancel(s.pathTimer);
    s.pathTimer = 0;
    s.changes.clear();
    while (!s.clients.empty()) s.drop(s.clients.begin()->first);
    s.loop.unwatch(s.listener.get());
    s.listener.reset();
    s.loop.unwatch(s.udp.get());
    s.udp.reset();
    s.destinations.clearLearned();
}

bool OscService::addTarget(const std::string &address, std::uint16_t port)
{
    in_addr a{};
    if (::inet_pton(AF_INET, address.c_str(), &a) != 1) return false;
    m_state->destinations.addTarget({ntohl(a.s_addr), port});
    return true;
}

void OscService::clearTargets() { m_state->destinations.clearTargets(); }

std::vector<std::string> OscService::pollSubscriptions()
{
    State &s = *m_state;
    std::vector<oscquery::Peer> peers;
    std::vector<int> ids;
    for (auto &[id, c] : s.clients) {
        if (!c.protocol.websocket() || c.closing) continue;
        State::Client *client = &c;
        peers.push_back({&c.protocol, [client] { return client->out.size(); },
                         [client](const oscquery::Bytes &frame) { // written after the sampling: a client dropped by it would be lost
                             client->out.insert(client->out.end(), frame.begin(), frame.end());
                             return true;
                         }});
        ids.push_back(id);
    }
    const auto sent = oscquery::pollSubscriptions(s.tree, peers);
    for (int id : ids) s.flush(id);
    return sent;
}

} // namespace pxs::core::net
