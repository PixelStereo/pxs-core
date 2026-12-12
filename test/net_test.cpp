#include <pxs/core/tree/bind.h>
// The server, the client and the announcement over real sockets of this machine
#include <pxs/core/net/client.h>
#include <pxs/core/net/discovery.h>
#include <pxs/core/net/server.h>
#include <pxs/core/tree/tree.h>

#include "check.h"

#include <barrier>
#include <random>
#include <thread>

using namespace pxs::core;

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

int main()
{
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
    serveAndConsume();
    announceAndDiscover();
    return pxs_test::finish("net");
}
