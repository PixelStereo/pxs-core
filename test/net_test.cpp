#include <pxs/core/tree/bind.h>
// The server, the client and the announcement over real sockets of this machine
#include <pxs/core/net/client.h>
#include <pxs/core/net/discovery.h>
#include <pxs/core/osc/codec.h>
#include <pxs/core/net/server.h>
#include <pxs/core/websocket/frame.h>
#include <pxs/core/tree/model.h>

#include "check.h"
#include "net/interfaces.h"
#include "net/socket.h"

#include <algorithm>
#include <atomic>
#include <barrier>
#include <chrono>
#include <cstring>
#include <cerrno>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include <random>
#include <set>
#include <thread>

#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace pxs::core;

// A device written by hand, on the loop of the test: what it answers, and what it leaves without an answer, is the test's to choose
class FakeDevice {
public:
    explicit FakeDevice(net::Loop &l) : m_loop(l), m_listener(net::makeSocket(AF_INET, SOCK_STREAM))
    {
        CHECK(net::bindTo(m_listener.get(), net::ipv4(INADDR_LOOPBACK, 0)) && ::listen(m_listener.get(), 64) == 0);
        m_loop.watch(m_listener.get(), [this](bool, bool) {
            while (net::Fd fd = net::acceptFrom(m_listener.get())) {
                const net::Handle raw = fd.get();
                m_peers[raw].fd = std::move(fd);
                m_loop.watch(raw, [this, raw](bool readable, bool) {
                    if (readable) read(raw);
                });
            }
        });
    }
    ~FakeDevice() { unplug(); }

    std::function<std::optional<std::string>(const std::string &target)> answer; // nothing: the request is left without an answer
    bool takesWebSockets = true;                                                 // else their handshake is left without an answer
    int webSocketsAsked = 0;
    std::vector<std::string> told; // the text frames received
    std::map<std::string, int> asked;

    std::uint16_t port() const { return net::boundPort(m_listener.get()); }
    void push(const osc::Message &message) { send(m_webSocket, websocket::encode(websocket::Binary, osc::encode(message))); }
    void dropWebSocket() { drop(m_webSocket); }
    void unplug()
    {
        while (!m_peers.empty()) drop(m_peers.begin()->first);
        if (m_listener) m_loop.unwatch(m_listener.get());
        m_listener.reset();
    }

private:
    struct Peer {
        net::Fd fd;
        std::string head;
        websocket::Bytes frames;
        bool webSocket = false;
    };
    void drop(net::Handle raw)
    {
        m_loop.unwatch(raw);
        m_peers.erase(raw);
    }
    static void send(net::Handle to, const websocket::Bytes &bytes)
    {
        CHECK(net::sendSome(to, bytes.data(), bytes.size()) == long(bytes.size()));
    }
    static websocket::Bytes bytes(const std::string &text) { return {text.begin(), text.end()}; }

    void read(net::Handle raw)
    {
        std::uint8_t data[4096];
        const long n = net::receiveSome(raw, data, sizeof data);
        if (n < 0 && net::wouldBlock(net::lastError())) return;
        if (n <= 0) return drop(raw);
        Peer &peer = m_peers[raw];
        if (peer.webSocket) {
            peer.frames.insert(peer.frames.end(), data, data + n);
            websocket::Frame frame;
            while (websocket::decode(peer.frames, 1 << 16, frame) == websocket::DecodeStatus::Frame)
                if (frame.opcode == websocket::Text) told.emplace_back(frame.payload.begin(), frame.payload.end());
            return;
        }
        peer.head.append(reinterpret_cast<const char *>(data), std::size_t(n));
        if (peer.head.find("\r\n\r\n") == std::string::npos) return;
        if (const auto key = peer.head.find("Sec-WebSocket-Key: "); key != std::string::npos) {
            ++webSocketsAsked;
            if (!takesWebSockets) return;
            const std::string nonce = peer.head.substr(key + 19, peer.head.find("\r\n", key) - key - 19);
            peer.webSocket = true;
            m_webSocket = raw;
            return send(raw,
                        bytes("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
                              websocket::acceptKey(nonce) + "\r\n\r\n"));
        }
        const std::string target = peer.head.substr(4, peer.head.find(' ', 4) - 4);
        ++asked[target];
        const auto body = answer(target);
        if (!body) return;
        send(raw, bytes("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + std::to_string(body->size()) + "\r\n\r\n" + *body));
        drop(raw);
    }

    net::Loop &m_loop;
    net::Fd m_listener;
    std::map<net::Handle, Peer> m_peers;
    net::Handle m_webSocket = net::kNoHandle;
};

// One value that the device never answers used to lose the whole device. More of them than the client asks at once: the others go on moving
static void aValueThatNeverComesIsLeftAlone()
{
    constexpr int kSilent = 9;
    net::Loop loop;
    FakeDevice device(loop);
    double level = 0;
    device.takesWebSockets = false;
    device.answer = [&level](const std::string &target) -> std::optional<std::string> {
        if (target == "/?HOST_INFO") return R"({"NAME":"slow","OSC_PORT":9,"EXTENSIONS":{"LISTEN":true}})";
        if (target == "/level?VALUE") return R"({"VALUE":[)" + std::to_string(level) + "]}";
        if (target != "/") return std::nullopt;
        std::string nodes = R"("level":{"FULL_PATH":"/level","TYPE":"f","ACCESS":3,"VALUE":[0.0]})";
        for (int i = 0; i < kSilent; ++i) {
            const std::string name = "a" + std::to_string(i);
            nodes += ",\"" + name + R"(":{"FULL_PATH":"/)" + name + R"(","TYPE":"f","ACCESS":3})";
        }
        return R"({"FULL_PATH":"/","CONTENTS":{)" + nodes + "}}";
    };
    net::OscQueryClient client(loop);
    std::string failure;
    double heard = -1;
    client.failed = [&failure](const std::string &why) { failure = why; };
    client.valueChanged = [&heard](const std::string &path, const ValueList &v) {
        if (path == "/level" && !v.empty()) heard = v[0].number().value_or(-1);
    };
    client.ready = [&client] {
        for (int i = 0; i < kSilent; ++i) client.listen("/a" + std::to_string(i));
        client.listen("/level");
    };
    client.open("127.0.0.1", device.port());
    loop.runUntil([&failure] { return !failure.empty(); }, 11500); // the nine have been waited for, and given up
    CHECK_EQ(failure, std::string());
    CHECK(client.state() == net::OscQueryClient::State::Ready);
    level = 0.75;
    CHECK(loop.runUntil([&heard] { return heard == 0.75; }, 1500));
    for (int i = 0; i < kSilent; ++i) CHECK_EQ(device.asked["/a" + std::to_string(i) + "?VALUE"], 1); // asked again much later
    // A WebSocket whose handshake is never answered does not keep the next one from being tried
    CHECK(device.webSocketsAsked >= 2 && !client.pushes());
    // The device itself goes: that is told at once
    device.unplug();
    CHECK(loop.runUntil([&failure] { return !failure.empty(); }, 3000));
    CHECK(client.state() == net::OscQueryClient::State::Failed);
}

// A signal has no value to poll: once the WebSocket had closed, none was ever heard again
static void aWebSocketThatClosesIsOpenedAgain()
{
    net::Loop loop;
    FakeDevice device(loop);
    device.answer = [](const std::string &target) -> std::optional<std::string> {
        if (target == "/?HOST_INFO") return R"({"NAME":"push","EXTENSIONS":{"LISTEN":true}})";
        if (target == "/level?VALUE") return R"({"VALUE":[0.5]})";
        if (target == "/beat?VALUE") return R"({"VALUE":[]})";
        return R"({"FULL_PATH":"/","CONTENTS":{"beat":{"FULL_PATH":"/beat","TYPE":"i","ACCESS":0},)"
               R"("level":{"FULL_PATH":"/level","TYPE":"f","ACCESS":3,"VALUE":[0.5]}}})";
    };
    net::OscQueryClient client(loop);
    std::string failure;
    int beats = 0;
    client.failed = [&failure](const std::string &why) { failure = why; };
    client.valueChanged = [&beats](const std::string &path, const ValueList &) { beats += path == "/beat"; };
    client.ready = [&client] { client.listen("/beat"); };
    client.open("127.0.0.1", device.port());
    const auto listens = [&device] { return std::count(device.told.begin(), device.told.end(), oscquery::commandJson("LISTEN", "/beat")); };
    CHECK(loop.runUntil([&] { return client.pushes() && listens() == 1; }, 3000));
    device.push(osc::Message{"/beat", "i", {1}});
    CHECK(loop.runUntil([&] { return beats == 1; }, 2000));

    device.dropWebSocket();
    CHECK(loop.runUntil([&] { return !client.pushes(); }, 2000));
    CHECK(loop.runUntil([&] { return client.pushes() && listens() == 2; }, 6000));
    device.push(osc::Message{"/beat", "i", {2}});
    CHECK(loop.runUntil([&] { return beats == 2; }, 2000));
    CHECK_EQ(device.webSocketsAsked, 2);
    CHECK_EQ(failure, std::string());

    // This device does not say where it hears OSC: on the port of its HTTP side
    CHECK_EQ(client.oscPort(), device.port());
    const net::Fd udp = net::makeSocket(AF_INET, SOCK_DGRAM);
    CHECK(net::bindTo(udp.get(), net::ipv4(INADDR_LOOPBACK, device.port())));
    CHECK(client.write("/level", {Value(0.25)}));
    std::uint8_t data[256];
    sockaddr_in from{};
    long size = -1;
    CHECK(loop.runUntil([&] { return (size = net::receiveDatagram(udp.get(), data, sizeof data, from)) > 0; }, 2000));
    std::vector<osc::Message> written;
    CHECK(size > 0 && osc::decode(data, std::size_t(size), written) && written.size() == 1 && written[0].address == "/level");
}

// A WebSocket client of the service that does only what the test makes it do
class RawClient {
public:
    explicit RawClient(std::uint16_t port, int receiveBuffer = 0) : m_fd(net::makeSocket(AF_INET, SOCK_STREAM))
    {
        if (receiveBuffer) net::setOption(m_fd.get(), SOL_SOCKET, SO_RCVBUF, receiveBuffer); // before connecting: the window stays small
        const sockaddr_in to = net::ipv4(INADDR_LOOPBACK, port);
        CHECK(::connect(m_fd.get(), net::generic(to), sizeof to) == 0 || net::connectPending(net::lastError()));
        const std::string upgrade = "GET / HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
        m_out.assign(upgrade.begin(), upgrade.end());
        const std::string listen = oscquery::commandJson("LISTEN", "/text");
        const auto frame =
            websocket::encodeMasked(websocket::Text, reinterpret_cast<const std::uint8_t *>(listen.data()), listen.size(), 7u);
        m_out.insert(m_out.end(), frame.begin(), frame.end());
    }
    bool said() { return net::drain(m_fd.get(), m_out) && m_out.empty(); }
    // What it was sent, up to `size` bytes; -1: the service closed the connection
    long read(std::size_t size)
    {
        std::vector<char> data(size);
        const long n = net::receiveSome(m_fd.get(), data.data(), size);
        if (n < 0 && net::wouldBlock(net::lastError())) return 0;
        if (n > 0 && m_got.size() < 64) m_got.append(data.data(), std::size_t(std::min<long>(n, 64)));
        return n > 0 ? n : -1;
    }
    const std::string &got() const { return m_got; }

private:
    net::Fd m_fd;
    std::vector<std::uint8_t> m_out;
    std::string m_got;
};

// Tablets asleep and tabs put aside keep their connection and never read it: they held the places of the service for ever
static void clientsThatSleepGiveTheirPlaceBack()
{
    net::Loop loop;
    tree::Tree t;
    const std::string words(1000, 'x');
    tree::Node &n = t.add("/text");
    n.type = "s";
    n.access = 1;
    n.get = [&words] { return ValueList{Value(words)}; };
    net::OscService server(loop, t, "places");
    net::ServiceOptions options;
    options.localOnly = true;
    options.pingMs = 100;
    CHECK(server.start(options));

    net::OscQueryClient awake(loop); // it answers the pings, and stays
    std::string failure;
    awake.failed = [&failure](const std::string &why) { failure = why; };
    awake.open("127.0.0.1", server.httpPort());
    CHECK(loop.runUntil([&] { return awake.pushes() && awake.state() == net::OscQueryClient::State::Ready; }, 5000));

    std::vector<RawClient> asleep;
    while (asleep.size() < oscquery::kMaxWebSockets - 1) asleep.emplace_back(server.httpPort());
    CHECK(loop.runUntil(
        [&] {
            for (RawClient &c : asleep) c.said();
            return server.webSocketCount() == oscquery::kMaxWebSockets;
        },
        5000));
    CHECK(loop.runUntil([&] { return server.webSocketCount() == 1; }, 5000));

    RawClient late(server.httpPort());
    CHECK(loop.runUntil([&] { return late.said() && late.read(4096) >= 0 && late.got().find("\r\n") != std::string::npos; }, 3000));
    CHECK(late.got().find(" 101 ") != std::string::npos);
    CHECK(awake.pushes() && failure.empty());
}

// One that reads slowly is there, though its answer to a ping waits behind all it has to read
static void aSlowReaderKeepsItsPlace()
{
    net::Loop loop;
    tree::Tree t;
    const std::string words(200000, 'x');
    tree::Node &n = t.add("/text");
    n.type = "s";
    n.access = 1;
    n.get = [&words] { return ValueList{Value(words)}; };
    net::OscService server(loop, t, "slow reader");
    net::ServiceOptions options;
    options.localOnly = true;
    options.pingMs = 100;
    CHECK(server.start(options));
    RawClient slow(server.httpPort(), 8192);
    CHECK(loop.runUntil([&] { return slow.said() && server.webSocketCount() == 1; }, 3000));

    const int values = loop.every(5, [&t] { t.changed("/text"); });
    const int reads = loop.every(10, [&slow] { slow.read(16384); });
    CHECK(!loop.runUntil([&server] { return server.webSocketCount() == 0; }, 2000)); // twenty pings
    loop.cancel(reads);
    CHECK(loop.runUntil([&server] { return server.webSocketCount() == 0; }, 5000));
    loop.cancel(values);
}

static void aHostSleepsOnWhatTheLoopWaitsOn()
{
    net::Loop loop;
    int changes = 0;
    loop.onChange([&] { ++changes; });
    CHECK(loop.nextDueMs() == -1);
    CHECK(loop.interest().size() == 1); // the wake-up alone
    const int timer = loop.after(50, [] {});
    CHECK(changes == 1);
    const int due = loop.nextDueMs();
    CHECK(due > 0 && due <= 50);
    loop.cancel(timer);
    CHECK(changes == 2 && loop.nextDueMs() == -1);
    loop.cancel(timer); // already gone: nothing to tell
    CHECK(changes == 2);
    // a post from another thread makes the wake-up readable, and runOnce(0) takes it
    bool ran = false;
    std::thread([&] { loop.post([&] { ran = true; }); }).join();
    loop.runOnce(0);
    CHECK(ran);

    int calls = 0;
    int second = 0;
    loop.after(0, [&] {
        ++calls;
        loop.cancel(second);
        loop.after(0, [&] { ++calls; });
        loop.runOnce(0);
    });
    second = loop.after(0, [&] { calls += 100; });
    loop.runOnce(0);
    CHECK(calls == 2);
    CHECK(loop.nextDueMs() == -1);
}

static void serveAndConsume()
{
    net::Loop loop;
    tree::Tree t;
    double level = 0.5;
    int goes = 0;
    tree::Node &n = t.add("/mix/level");
    n.type = "f";
    n.access = 3;
    n.get = [&level] { return ValueList{Value(float(level))}; };
    n.set = [&level](const ValueList &v) {
        level = v.empty() ? 0 : v[0].number().value_or(0);
        return true;
    };
    t.addAction("/go", "N", [&goes](const ValueList &) {
        ++goes;
        return true;
    });
    t.addSignal("/beat", "i");
    t.add("/with space").access = 0;

    net::OscService server(loop, t, "test");
    net::ServiceOptions options;
    options.localOnly = true;
    CHECK(server.start(options));
    CHECK(server.httpPort() != 0 && server.oscPort() != 0);
    int received = 0;
    server.received = [&received](const osc::Message &, int) { ++received; };

    net::OscQueryClient client(loop);
    bool ready = false;
    int treeChanges = 0;
    std::string failure;
    std::vector<ValueList> levels;
    int beats = 0;
    client.ready = [&ready] { ready = true; };
    client.treeChanged = [&treeChanges] { ++treeChanges; };
    client.failed = [&failure](const std::string &why) { failure = why; };
    client.valueChanged = [&](const std::string &path, const ValueList &v) {
        if (path == "/mix/level") levels.push_back(v);
        if (path == "/beat") ++beats;
    };
    client.open("localhost", server.httpPort());
    CHECK(loop.runUntil([&] { return ready || !failure.empty(); }, 5000));
    CHECK(failure.empty());
    CHECK_EQ(client.name(), std::string("test"));
    CHECK(client.tree().find("/mix/level") != nullptr);

    client.listen("/mix/level");
    client.listen("/beat");
    CHECK(loop.runUntil([&] { return client.pushes() && server.webSocketCount() == 1 && !levels.empty(); }, 5000));

    // The application writes: pushed to the listener
    level = 0.75;
    t.changed("/mix/level");
    CHECK(loop.runUntil([&] { return !levels.empty() && levels.back() == ValueList{Value(0.75)}; }, 3000));
    // Producers post to the tree owner.
    std::thread([&] { loop.post([&t] { t.fire("/beat", {Value(3)}); }); }).join();
    CHECK(loop.runUntil([&] { return beats > 0; }, 3000));
    // The client writes over OSC
    CHECK(client.write("/mix/level", {Value(0.25)}));
    CHECK(client.write("/go", {}));
    CHECK(loop.runUntil([&] { return level == 0.25 && goes == 1; }, 3000));
    CHECK_EQ(received, 2);

    // The address space changes
    t.add("/mix/pan").access = 1;
    CHECK(loop.runUntil([&] { return client.tree().find("/mix/pan") != nullptr; }, 5000));
    t.remove("/mix/pan");
    CHECK(loop.runUntil([&] { return client.tree().find("/mix/pan") == nullptr; }, 5000));
    CHECK(treeChanges >= 2);

    // The server goes: the client says so
    server.stop();
    CHECK(loop.runUntil([&] { return client.state() == net::OscQueryClient::State::Failed; }, 8000));

    ready = false;
    failure.clear();
    client.open("no such host", 1);
    CHECK(loop.runUntil([&] { return !failure.empty(); }, 6000));
}

static void announceAndDiscover()
{
    net::Loop loop;
    const std::string name = "pxs-test-" + std::to_string(std::random_device{}()); // unique on the network
    net::Discovery discovery(loop);
    bool found = false, lost = false;
    std::uint16_t port = 0;
    discovery.found = [&](const mdns::Device &d) {
        if (d.name != name) return;
        found = true;
        port = d.port;
    };
    discovery.lost = [&](const mdns::Device &d) {
        if (d.name == name) lost = true;
    };
    discovery.log = [](const std::string &s) { std::printf("%s\n", s.c_str()); };
    CHECK(discovery.start());
    net::Announcer announcer(loop);
    announcer.log = discovery.log;
    CHECK(announcer.start(name, {{"_oscjson._tcp", 4321}}));
    CHECK(loop.runUntil([&] { return found; }, 8000));
    CHECK_EQ(port, 4321);
    announcer.stop();
    CHECK(loop.runUntil([&] { return lost; }, 3000));
}

// Two of one name (a show's main and backup machines): the second takes another name, and both are found
static void twoOfOneName()
{
    net::Loop loop;
    const std::string name = "pxs-twin-" + std::to_string(std::random_device{}());
    std::map<std::string, std::uint16_t> ports;
    net::Discovery discovery(loop);
    int told = 0;
    discovery.found = [&](const mdns::Device &d) {
        if (d.name.rfind(name, 0) != 0) return;
        ++told;
        ports[d.name] = d.port;
    };
    CHECK(discovery.start());
    net::Announcer first(loop), second(loop);
    CHECK(first.start(name, {{"_oscjson._tcp", 4321}}));
    CHECK(second.start(name, {{"_oscjson._tcp", 4322}}));
    CHECK(loop.runUntil([&] { return ports.size() == 2; }, 10000));
    loop.runUntil([] { return false; }, 1500); // neither goes back and forth
    CHECK_EQ(told, 2);
    CHECK_EQ(ports.count(name), 1u);
    CHECK(ports.size() == 2 && ports.begin()->second != ports.rbegin()->second);
}

// A program knows what it announces itself, under the name it was left with; the same name and port of another machine are not its own
static void oneKnowsItself()
{
    net::Loop loop;
    const std::string name = "pxs-self-" + std::to_string(std::random_device{}());
    std::map<std::string, bool> own;
    net::Discovery discovery(loop);
    discovery.found = [&](const mdns::Device &d) {
        if (d.name.rfind(name, 0) == 0) own[d.name] = d.own;
    };
    CHECK(discovery.start());
    net::Announcer announcer(loop);
    CHECK(announcer.start(name, {{"_oscjson._tcp", 4321}}));
    // A machine that has the name already, at 192.0.2.1, says so to the group
    const net::Fd other = net::makeSocket(AF_INET, SOCK_DGRAM);
    const auto packet = mdns::buildResponse(name, "pxs-elsewhere", {{"_oscjson._tcp", 4321}}, {0xC0000201}, 120);
    bool sent = false; // on each card: a machine may have no route of its own to the group
    for (const net::Interface &card : net::listInterfaces(true)) {
        in_addr from{};
        from.s_addr = htonl(card.address);
        if (net::setOption(other.get(), IPPROTO_IP, IP_MULTICAST_IF, from))
            sent = net::sendDatagram(other.get(), packet.data(), packet.size(), net::ipv4(0xE00000FB, mdns::kPort)) || sent;
    }
    CHECK(sent);
    CHECK(loop.runUntil([&] { return own.size() == 2; }, 10000));
    CHECK(own.size() == 2 && !own[name]);
    for (const auto &[found, isOwn] : own) CHECK_EQ(isOwn, found != name);
    for (const mdns::Device &d : discovery.devices())
        if (d.name.rfind(name, 0) == 0) CHECK_EQ(d.own, d.name != name);
}

// Started before the network is there: announced and found once it is
static void aNetworkThatComesLater()
{
    static bool up = false;
    static const net::InterfaceList real = net::listInterfaces;
    net::listInterfaces = [](bool multicastOnly) { return up ? real(multicastOnly) : std::vector<net::Interface>{}; };
    {
        net::Loop loop;
        const std::string name = "pxs-late-" + std::to_string(std::random_device{}());
        int found = 0;
        net::Discovery discovery(loop);
        discovery.found = [&](const mdns::Device &d) { found += d.name == name; };
        net::Announcer announcer(loop);
        int complaints = 0;
        discovery.log = announcer.log = [&](const std::string &s) { complaints += s.find("cannot") != std::string::npos; };
        CHECK(discovery.start());
        CHECK(announcer.start(name, {{"_oscjson._tcp", 4321}}));
        CHECK(!loop.runUntil([&] { return found > 0; }, 2500));
        up = true;
        CHECK(loop.runUntil([&] { return found > 0; }, 10000));
        CHECK(found == 1 && complaints == 0);
    }
    net::listInterfaces = real;
}

// A machine with two cards says on each the address it has there (RFC 6762, section 6.2): a phone that hears the other one cannot reach it
static void eachCardSaysItsOwnAddress()
{
    static const net::InterfaceList real = net::listInterfaces;
    constexpr std::uint32_t kElsewhere = 0xC6336401; // 198.51.100.1, on a card that is not there
    net::listInterfaces = [](bool multicastOnly) {
        std::vector<net::Interface> cards = real(multicastOnly);
        std::erase_if(cards,
                      [](const net::Interface &i) { return mdns::isLoopback(i.address); }); // this machine alone hears it, and is told all
        if (!multicastOnly) cards.insert(cards.begin(), {kElsewhere, 0xFFFFFF00, 4242});
        return cards;
    };
    {
        net::Loop loop;
        const std::string name = "pxs-cards-" + std::to_string(std::random_device{}());
        std::uint32_t address = 0;
        net::Discovery discovery(loop);
        discovery.found = [&](const mdns::Device &d) {
            if (d.name == name) address = d.address;
        };
        CHECK(discovery.start());
        net::Announcer announcer(loop);
        CHECK(announcer.start(name, {{"_oscjson._tcp", 4321}}));
        CHECK(loop.runUntil([&] { return address != 0; }, 8000));
        const auto own = net::localAddresses();
        CHECK(address != kElsewhere && std::find(own.begin(), own.end(), address) != own.end());
    }
    net::listInterfaces = real;
}

static void queuedWritesRunOnTheOwner()
{
    net::Loop loop;
    tree::Tree t;
    tree::Declaration d("/effect");
    bool called = false;
    d.add("/effect/go", tree::Kind::Action, "N").set = [&](const ValueList &) {
        CHECK(loop.onThread());
        called = true;
        return true;
    };
    auto registration = std::move(d).mount(t);
    auto submit = [&] {
        std::thread producer([post = loop.poster(), write = registration.queuedWrite("go", {})] {
            post(write);
        });
        producer.join();
    };
    submit();
    CHECK(!called);
    CHECK(loop.runUntil([&] { return called; }, 1000));
    called = false;
    submit();
    registration.reset();
    bool drained = false;
    loop.post([&] { drained = true; });
    CHECK(loop.runUntil([&] { return drained; }, 1000) && !called);
}

static void destroyFromAHandler()
{
    for (const bool stopOnly : {false, true}) {
        net::Loop loop;
        tree::Tree tree;
        auto service = std::make_unique<net::OscService>(loop, tree, "handler");
        int received = 0;
        service->received = [&](const osc::Message &, int) { ++received; };
        bool ran = false;
        tree.addAction("/quit", "N", [&](const ValueList &) {
            if (stopOnly) service->stop();
            else service.reset();
            return ran = true;
        });
        net::ServiceOptions options;
        options.localOnly = true;
        CHECK(service->start(options));
        net::OscQueryClient client(loop);
        bool ready = false;
        client.ready = [&] { ready = true; };
        client.open("127.0.0.1", service->httpPort());
        CHECK(loop.runUntil([&] { return ready; }, 5000));
        CHECK(client.write("/quit", {}));
        CHECK(loop.runUntil([&] { return ran; }, 3000));
        CHECK(received == 0 && (stopOnly ? !service->running() : !service));
    }
}

static void destroyDuringDispatch()
{
    net::Loop loop;
    tree::Tree tree;
    tree.add("/probe");
    std::unique_ptr<net::OscService> service;
    tree.addObserver([&](const auto &, const auto &) { service.reset(); });
    tree.addStructureObserver([&](const auto &, auto) { service.reset(); });
    net::ServiceOptions options;
    options.localOnly = true;
    for (bool structure : {false, true}) {
        service = std::make_unique<net::OscService>(loop, tree, "lifetime");
        CHECK(service->start(options));
        if (structure) tree.add("/another");
        else tree.setLocked("/probe", true);
        CHECK(!service);
    }
}

#ifdef __linux__
// A device that stops answering: every tick asked it again for each followed value, and an unanswered request lives 5 s, so the sockets of
// the process piled up (a few dozen followed values reach the limit of open files). The ones in flight are limited.
static void aSilentDeviceDoesNotPileUpRequests()
{
    const int listener = ::socket(AF_INET, SOCK_STREAM, 0);
    CHECK(listener >= 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(::bind(listener, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0 && ::listen(listener, 512) == 0);
    socklen_t length = sizeof a;
    ::getsockname(listener, reinterpret_cast<sockaddr *>(&a), &length);
    const std::uint16_t port = ntohs(a.sin_port);

    std::atomic<int> accepted{0};
    std::thread device([&] {
        std::vector<int> held; // never answered, never closed until the end
        for (;;) {
            const int fd = ::accept(listener, nullptr, nullptr);
            if (fd < 0) break;
            const int n = ++accepted;
            char request[512];
            const long got = n <= 2 ? ::recv(fd, request, sizeof request - 1, 0) : 0; // only the two first requests are answered
            if (n <= 2 && got > 0) {
                request[got] = 0;
                const std::string body = std::strstr(request, "HOST_INFO") ? R"({"NAME":"mute","OSC_PORT":9})" : R"({"FULL_PATH":"/","CONTENTS":{}})";
                const std::string reply = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
                ::send(fd, reply.data(), reply.size(), MSG_NOSIGNAL);
                ::close(fd);
            } else {
                held.push_back(fd);
            }
        }
        for (int fd : held) ::close(fd);
    });

    {
        net::Loop loop;
        net::OscQueryClient client(loop);
        bool ready = false;
        client.ready = [&ready] { ready = true; };
        client.open("127.0.0.1", port);
        CHECK(loop.runUntil([&] { return ready; }, 5000));
        for (int i = 0; i < 20; ++i) client.listen("/value/" + std::to_string(i));
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500); // ten ticks
        loop.runUntil([&] { return std::chrono::steady_clock::now() > end; }, 4000);
        CHECK(accepted.load() < 80); // 2 answered + the 20 asked at once + what the ticks may add; it was about 200
    }
    ::shutdown(listener, SHUT_RDWR);
    ::close(listener);
    device.join();
}

// What an application with its own HOST_INFO and its own interface asks of the service
static void theServiceHonoursItsOptions()
{
    net::Loop loop;
    tree::Tree t;
    t.add("/probe");
    net::OscService bad(loop, t, "bad");
    net::ServiceOptions options;
    options.bindAddress = "not an address";
    CHECK(!bad.start(options)); // not a fallback to another interface

    net::OscService server(loop, t, "options");
    options.bindAddress = "127.0.0.1";
    options.announce = false;
    options.extensionsJson = R"({"VALUE":true})";
    options.moreJson = R"({"WS_PORT":0,"X_APP":"yes"})";
    CHECK(server.start(options));

    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    CHECK(fd >= 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(server.httpPort());
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(::connect(fd, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0);
    const std::string request = "GET /?HOST_INFO HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n";
    CHECK(::send(fd, request.data(), request.size(), MSG_NOSIGNAL) == long(request.size()));
    std::string answer;
    CHECK(loop.runUntil(
        [&] {
            char buffer[2048];
            const long n = ::recv(fd, buffer, sizeof buffer, MSG_DONTWAIT);
            if (n > 0) answer.append(buffer, std::size_t(n));
            return answer.find("X_APP") != std::string::npos;
        },
        3000));
    CHECK(answer.find(R"("EXTENSIONS":{"VALUE":true})") != std::string::npos);
    CHECK(answer.find(R"("X_APP":"yes")") != std::string::npos);
    ::close(fd);
}

// Who hears what over UDP, and who may read the answers from a page of another site
static void feedbackGoesToTheSenderAndSignalsToTheTargets()
{
    net::Loop loop;
    tree::Tree t;
    double level = 0.5;
    tree::Node &n = t.add("/level");
    n.type = "f";
    n.access = 3;
    n.get = [&level] { return ValueList{Value(float(level))}; };
    n.set = [&level](const ValueList &v) {
        level = v.empty() ? 0 : v[0].number().value_or(0);
        return true;
    };
    t.addSignal("/peak", "f");
    net::OscService server(loop, t, "routing");
    net::ServiceOptions options;
    options.bindAddress = "127.0.0.1";
    options.announce = false;
    CHECK(server.start(options));

    const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(fd >= 0);
    sockaddr_in me{};
    me.sin_family = AF_INET;
    me.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(::bind(fd, reinterpret_cast<sockaddr *>(&me), sizeof me) == 0);
    socklen_t length = sizeof me;
    ::getsockname(fd, reinterpret_cast<sockaddr *>(&me), &length);
    sockaddr_in app = me;
    app.sin_port = htons(server.oscPort());

    std::vector<osc::Message> heard;
    const auto listen = [&] {
        std::uint8_t buffer[2048];
        const long got = ::recv(fd, buffer, sizeof buffer, MSG_DONTWAIT);
        if (got > 0) osc::decode(buffer, std::size_t(got), heard);
    };
    const osc::Bytes write = osc::encode(osc::Message{"/level", "f", {0.25f}});
    CHECK(::sendto(fd, write.data(), write.size(), 0, reinterpret_cast<sockaddr *>(&app), sizeof app) == long(write.size()));
    CHECK(loop.runUntil([&] { return level == 0.25; }, 3000));

    t.changed("/level");
    t.fire("/peak", {Value(0.9)}); // a signal does not go to someone who only wrote a parameter
    CHECK(loop.runUntil([&] { listen(); return !heard.empty(); }, 3000));
    loop.runUntil([&] { listen(); return false; }, 150);
    CHECK(heard.size() == 1 && heard[0].address == "/level");

    CHECK(server.addTarget("127.0.0.1", ntohs(me.sin_port))); // a destination of the application gets the signals
    t.fire("/peak", {Value(0.9)});
    CHECK(loop.runUntil([&] { listen(); return heard.size() >= 2; }, 3000));
    CHECK(heard.size() == 2 && heard[1].address == "/peak");
    ::close(fd);
}

static std::string hostInfoOf(net::Loop &loop, std::uint16_t port)
{
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    std::string answer;
    if (::connect(fd, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0) return answer;
    const std::string request = "GET /?HOST_INFO HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n";
    ::send(fd, request.data(), request.size(), MSG_NOSIGNAL);
    loop.runUntil(
        [&] {
            char buffer[2048];
            const long n = ::recv(fd, buffer, sizeof buffer, MSG_DONTWAIT);
            if (n > 0) answer.append(buffer, std::size_t(n));
            return answer.find('}') != std::string::npos && answer.find("\r\n\r\n") != std::string::npos;
        },
        3000);
    ::close(fd);
    return answer;
}

// A page of another site may read the answers, unless the application is for this computer only
static void aPageOfAnotherSiteReadsUnlessLocalOnly()
{
    net::Loop loop;
    tree::Tree t, quiet;
    net::OscService open(loop, t, "open"), local(loop, quiet, "local");
    net::ServiceOptions options;
    options.announce = false;
    CHECK(open.start(options));
    options.localOnly = true;
    CHECK(local.start(options));
    const std::string a = hostInfoOf(loop, open.httpPort()), b = hostInfoOf(loop, local.httpPort());
    CHECK(a.find("200 OK") != std::string::npos && a.find("Access-Control-Allow-Origin: *") != std::string::npos);
    CHECK(b.find("200 OK") != std::string::npos && b.find("Access-Control-Allow-Origin") == std::string::npos);
}

// A peer that pings and never reads what comes back: the pongs queue up on our side. It is dropped past kMaxBacklog, not fed without limit
static void aPeerThatNeverReadsIsDropped()
{
    net::Loop loop;
    tree::Tree t;
    t.add("/probe");
    net::OscService server(loop, t, "backlog");
    net::ServiceOptions options;
    options.localOnly = true;
    CHECK(server.start(options));

    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    CHECK(fd >= 0);
    const int small = 4096;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &small, sizeof small); // before connect: the window stays small, so the server's output queues
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(server.httpPort());
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(::connect(fd, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0);
    const std::string request = "GET / HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
    CHECK(::send(fd, request.data(), request.size(), MSG_NOSIGNAL) == long(request.size()));
    CHECK(loop.runUntil([&] { return server.webSocketCount() == 1; }, 3000));

    const std::vector<std::uint8_t> payload(125, 'p');
    const auto ping = websocket::encodeMasked(websocket::Ping, payload.data(), payload.size(), 0x01020304u);
    bool gone = false;
    long sent = 0;
    CHECK(loop.runUntil(
        [&] {
            for (int i = 0; i < 64 && !gone; ++i) {
                const long n = ::send(fd, ping.data(), ping.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
                if (n > 0) sent += n;
                else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) gone = true; // reset: the server closed it
            }
            return gone || server.webSocketCount() == 0;
        },
        15000));
    CHECK(server.webSocketCount() == 0);
    CHECK(sent < (64l << 20)); // dropped long before 64 MiB of pings
    ::close(fd);
}
#endif

#ifndef _WIN32
// A client that writes a value and closes at once, all of it in one segment: the value is written all the same
static void whatIsSaidBeforeClosingIsHeard()
{
    net::Loop loop;
    tree::Tree t;
    int heard = 0;
    net::OscService server(loop, t, "farewell");
    server.addReceiver([&](const osc::Message &m, int) { heard += m.address == "/go"; });
    net::ServiceOptions options;
    options.localOnly = true;
    CHECK(server.start(options));

    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(server.httpPort());
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(::connect(fd, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0);
    const std::string request = "GET / HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
    std::vector<std::uint8_t> bytes(request.begin(), request.end());
    const auto value = websocket::encodeMasked(websocket::Binary, osc::encode(osc::Message{"/go", "", {}}), 0x01020304u);
    const auto bye = websocket::encodeMasked(websocket::Close, websocket::Bytes(), 0x01020304u);
    bytes.insert(bytes.end(), value.begin(), value.end());
    bytes.insert(bytes.end(), bye.begin(), bye.end());
    CHECK(::send(fd, bytes.data(), bytes.size(), 0) == long(bytes.size()));
    CHECK(loop.runUntil([&] { return heard == 1; }, 3000));
    ::close(fd);
}
#endif

// Every followed value is polled, however many there are: the requests in flight are limited, not the values that are asked for
static void everyFollowedValueIsPolled()
{
    constexpr int kCount = 70;
    net::Loop loop;
    tree::Tree t;
    std::vector<double> values(kCount, 0.0);
    for (int i = 0; i < kCount; ++i) {
        tree::Node &n = t.add("/poll/v" + std::to_string(i));
        n.type = "f";
        n.access = 1;
        n.get = [&values, i] { return ValueList{Value(float(values[std::size_t(i)]))}; }; // read by the server when asked: no write goes through the tree
    }
    net::OscService server(loop, t, "poll");
    net::ServiceOptions options;
    options.localOnly = true;
    CHECK(server.start(options));
    net::OscQueryClient client(loop);
    bool ready = false;
    std::set<std::string> heard;
    client.ready = [&ready] { ready = true; };
    client.valueChanged = [&heard](const std::string &path, const ValueList &v) {
        if (!v.empty() && v[0].number().value_or(0) == 5.0) heard.insert(path);
    };
    client.open("127.0.0.1", server.httpPort());
    CHECK(loop.runUntil([&] { return ready; }, 5000));
    for (int i = 0; i < kCount; ++i) client.listen("/poll/v" + std::to_string(i));
    loop.runUntil([] { return false; }, 400); // the values asked for on listen
    std::fill(values.begin(), values.end(), 5.0);
    loop.runUntil([&] { return heard.size() == std::size_t(kCount); }, 6000);
    CHECK(heard.size() == std::size_t(kCount));
}

// As many values as a client may follow, from a device that runs on its own: it refuses connections past a limit, and one refused is
// a device lost for the client
static void aClientFollowsAllItMay()
{
    const int count = int(oscquery::kMaxListened);
    std::atomic<int> port{0};
    std::atomic<bool> stop{false};
    std::thread device([&] {
        net::Loop loop;
        tree::Tree t;
        for (int i = 0; i < count; ++i) {
            tree::Node &n = t.add("/all/v" + std::to_string(i));
            n.type = "f";
            n.access = 1;
            n.get = [i] { return ValueList{Value(float(i))}; };
        }
        net::OscService server(loop, t, "all");
        net::ServiceOptions options;
        options.localOnly = true;
        port = server.start(options) ? server.httpPort() : -1;
        while (!stop) loop.runOnce(20);
    });
    while (!port) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(port > 0);
    {
        net::Loop loop;
        net::OscQueryClient client(loop);
        std::set<std::string> heard;
        std::string why;
        client.ready = [&] {
            for (int i = 0; i < count; ++i) client.listen("/all/v" + std::to_string(i));
        };
        client.valueChanged = [&heard](const std::string &path, const ValueList &) { heard.insert(path); };
        client.failed = [&why](const std::string &reason) { why = reason; };
        client.open("127.0.0.1", std::uint16_t(port.load()));
        loop.runUntil([&] { return !why.empty() || heard.size() == std::size_t(count); }, 8000);
        CHECK(why.empty());
        CHECK(heard.size() == std::size_t(count));
    }
    stop = true;
    device.join();
}

static void largeNamespace()
{
    net::Loop loop;
    tree::Tree model;
    for (int i = 0; i < 2500; ++i) {
        auto &node = model.add("/bank/fader" + std::to_string(i));
        node.type = "f";
        node.access = 3;
    }
    net::OscService server(loop, model, "wide");
    net::ServiceOptions options;
    options.localOnly = true;
    CHECK(server.start(options));
    net::OscQueryClient client(loop);
    int ready = 0, changes = 0;
    client.ready = [&] { CHECK(loop.onThread()); ++ready; };
    client.treeChanged = [&] { CHECK(loop.onThread()); ++changes; };
    client.open("127.0.0.1", server.httpPort());
    CHECK(loop.runUntil([&] { return ready == 1; }, 10000));
    CHECK(client.tree().find("/bank/fader2499"));
    model.add("/extra").type = "i";
    client.refresh();
    CHECK(loop.runUntil([&] { return changes == 1; }, 10000));
    CHECK(client.tree().find("/extra"));
    client.refresh();
    client.close();
    client.open("127.0.0.1", server.httpPort());
    CHECK(loop.runUntil([&] { return ready == 2; }, 10000));
    CHECK(changes == 1);
}

// Those that wait for the client's poll, or for what it gives up, are tests of their own (CMakeLists.txt), so that they run beside the rest
int main(int argc, char **argv)
{
    const std::string only = argc > 1 ? argv[1] : "";
    if (only == "polling") {
        everyFollowedValueIsPolled();
        aClientFollowsAllItMay();
        return pxs_test::finish("net polling");
    }
#ifdef __linux__
    if (only == "silent-device") {
        aSilentDeviceDoesNotPileUpRequests();
        return pxs_test::finish("net silent-device");
    }
#endif
    if (only == "silent-values") {
        aValueThatNeverComesIsLeftAlone();
        return pxs_test::finish("net silent-values");
    }
    CHECK(only.empty()); // a name that is none of these would pass without a test
    net::Loop limited(2);
    int ran = 0;
    CHECK(limited.post([&] { ++ran; }));
    CHECK(limited.poster()([&] { ++ran; }));
    CHECK(!limited.post([&] { ++ran; }) && limited.dropped() == 1);
    limited.runOnce(0);
    CHECK(ran == 2 && limited.post([&] { ++ran; }));
    limited.runOnce(0);
    CHECK(ran == 3);
    tree::Tree owner;
    bool foreign = false;
    std::thread([&] { foreign = !owner.onThread(); }).join();
    CHECK(foreign && owner.onThread());
    destroyDuringDispatch();
#ifndef _WIN32
    whatIsSaidBeforeClosingIsHeard();
#endif
    destroyFromAHandler();
    largeNamespace();
#ifdef __linux__
    aPeerThatNeverReadsIsDropped();
#endif
    // The poster may be running as the owner closes its queue.
    std::barrier<> start(2);
    auto closing = std::make_unique<net::Loop>();
    auto held = std::make_shared<int>(1);
    std::thread producer([&, post = closing->poster()] {
        start.arrive_and_wait();
        for (int i = 0; i < 128; ++i) post([held] { CHECK(false); });
    });
    start.arrive_and_wait();
    closing.reset();
    producer.join();
    CHECK(held.use_count() == 1);

    net::Loop::Poster late;
    {
        net::Loop loop;
        late = loop.poster();
    }
    auto capture = std::make_shared<int>(0);
    std::thread([&] { late([capture] { CHECK(false); }); }).join();
    CHECK(capture.use_count() == 1);
    queuedWritesRunOnTheOwner();
    aHostSleepsOnWhatTheLoopWaitsOn();
#ifdef __linux__
    theServiceHonoursItsOptions();
    feedbackGoesToTheSenderAndSignalsToTheTargets();
    aPageOfAnotherSiteReadsUnlessLocalOnly();
#endif
    aWebSocketThatClosesIsOpenedAgain();
    clientsThatSleepGiveTheirPlaceBack();
    aSlowReaderKeepsItsPlace();
    serveAndConsume();
    announceAndDiscover();
    eachCardSaysItsOwnAddress();
    twoOfOneName();
    oneKnowsItself();
    aNetworkThatComesLater();
    return pxs_test::finish("net");
}
