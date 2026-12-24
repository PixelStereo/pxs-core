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

#include <atomic>
#include <barrier>
#include <chrono>
#include <cstring>
#include <cerrno>
#include <map>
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
// The whole of a client's work over IPv6, by an address and by a card's address
static void aClientOverIpv6()
{
    net::Loop loop;
    tree::Tree t;
    double level = 0.5;
    tree::Node &n = t.add("/level");
    n.type = "f";
    n.access = 3;
    n.get = [&level] { return ValueList{Value(level)}; };
    n.set = [&level](const ValueList &v) {
        level = v.empty() ? 0 : v[0].number().value_or(0);
        return true;
    };
    net::OscService server(loop, t, "six");
    net::ServiceOptions options;
    options.bindAddress = "::1";
    options.announce = false;
    if (!server.start(options)) return; // this machine has no IPv6
    for (const char *host : {"::1", "[::1]"}) {
        net::OscQueryClient client(loop);
        client.open(host, server.httpPort());
        CHECK(loop.runUntil([&] { return client.state() == net::OscQueryClient::State::Ready && client.pushes(); }, 5000));
        level = 0.5;
        CHECK(client.write("/level", {Value(0.25)}));
        CHECK(loop.runUntil([&] { return level == 0.25; }, 3000));
    }
    net::OscQueryClient four(loop);
    four.open("127.0.0.1", server.httpPort());
    CHECK(loop.runUntil([&] { return four.state() == net::OscQueryClient::State::Failed; }, 5000)); // it is on that address alone
}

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

// The two that wait for the client's poll, every quarter of a second, are tests of their own (CMakeLists.txt), so that they run beside the rest
int main(int argc, char **argv)
{
    const std::string only = argc > 1 ? argv[1] : "";
    if (only == "polling") {
        everyFollowedValueIsPolled();
        aClientFollowsAllItMay();
        aClientOverIpv6();
        return pxs_test::finish("net polling");
    }
#ifdef __linux__
    if (only == "silent-device") {
        aSilentDeviceDoesNotPileUpRequests();
        return pxs_test::finish("net silent-device");
    }
#endif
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
    serveAndConsume();
    announceAndDiscover();
    twoOfOneName();
    oneKnowsItself();
    aNetworkThatComesLater();
    return pxs_test::finish("net");
}
