#include <pxs/core/oscquery/client.h>
#include <pxs/core/oscquery/server.h>
#include <pxs/core/tree/model.h>

#include "check.h"

#include <algorithm>
#include <chrono>

using namespace pxs::core;
using namespace pxs::core::oscquery;

static Bytes bytes(const std::string &s) { return Bytes(s.begin(), s.end()); }

static ServerConnection::Input feed(ServerConnection &c, const Bytes &in, const tree::Tree &t, bool may = true)
{
    return c.receive(in.data(), in.size(), t, ServerSettings(), may);
}

static HttpResponse::State read(HttpResponse &r, const Bytes &in) { return r.add(in.data(), in.size()); }

static void server()
{
    tree::Tree t;
    double level = 0.5;
    tree::Node &n = t.add("/level");
    n.type = "f";
    n.access = 3;
    n.get = [&level] { return ValueList{Value(float(level))}; };

    ServerConnection get;
    const auto answer = feed(get, bytes("GET /level?VALUE HTTP/1.1\r\nHost: x\r\n\r\n"), t);
    CHECK(answer.close);
    HttpResponse r;
    CHECK(read(r, answer.send) == HttpResponse::State::Done);
    CHECK_EQ(r.status(), 200);
    CHECK(r.body().find("0.5") != std::string::npos);
    CHECK_EQ(r.header("access-control-allow-origin"), std::string("*"));

    const std::string upgrade = "GET / HTTP/1.1\r\nUpgrade: websocket\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n";
    ServerConnection refused;
    CHECK(feed(refused, bytes(upgrade + "Origin: http://evil.example\r\n\r\n"), t).close);
    CHECK(!refused.websocket());
    ServerConnection full;
    CHECK(feed(full, bytes(upgrade + "\r\n"), t, false).close);

    ServerConnection ws;
    const auto up = feed(ws, bytes(upgrade + "\r\n"), t);
    CHECK(up.upgraded && !up.close);
    HttpResponse switched;
    CHECK(read(switched, up.send) == HttpResponse::State::Done);
    CHECK_EQ(switched.status(), 101);
    CHECK_EQ(switched.header("sec-websocket-accept"), std::string("s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));

    const Bytes listen = websocket::encodeMasked(websocket::Text, bytes(commandJson("LISTEN", "/level")), 0x01020304u);
    feed(ws, listen, t);
    CHECK(ws.listening("/level"));
    const Bytes packet = osc::encode(osc::Message{"/level", "f", {0.25f}});
    Bytes two = websocket::encodeMasked(websocket::Binary, packet, 7u);
    const Bytes ping = websocket::encodeMasked(websocket::Ping, bytes("hi"), 9u);
    two.insert(two.end(), ping.begin(), ping.end());
    const auto got = feed(ws, two, t);
    CHECK(got.packets.size() == 1 && got.packets[0] == packet);
    Bytes pong = got.send;
    websocket::Frame frame;
    CHECK(websocket::decodeFromServer(pong, 1000, frame) == websocket::DecodeStatus::Frame);
    CHECK_EQ(frame.opcode, int(websocket::Pong));

    std::vector<Bytes> written;
    std::vector<Peer> peers = {{&ws, [] { return std::size_t(0); }, [&written](const Bytes &f) {
                                    written.push_back(f);
                                    return true;
                                }}};
    CHECK_EQ(pollSubscriptions(t, peers).size(), 1u);
    CHECK(pollSubscriptions(t, peers).empty()); // unchanged
    level = 1;
    CHECK_EQ(pollSubscriptions(t, peers).size(), 1u);
    CHECK_EQ(written.size(), 2u);

    PathChanges changes;
    t.add("/a/b").access = 1;
    changes.note("/a", tree::Tree::Change::Added);
    changes.note("/a/b", tree::Tree::Change::Added);
    changes.note("/gone", tree::Tree::Change::Removed);
    const auto told = changes.take(t);
    CHECK_EQ(told.size(), 2u);
    CHECK(told.size() == 2 && told[0].find("PATH_ADDED") != std::string::npos && told[1].find("PATH_REMOVED") != std::string::npos);
    CHECK(!told.empty() && saysTreeChanged(told[0]));
    for (int i = 0; i < 70; ++i) changes.note("/x/" + std::to_string(i), tree::Tree::Change::Removed);
    const auto many = changes.take(t);
    CHECK(many.size() == 1 && many[0].find("PATH_CHANGED") != std::string::npos);

    const int watch = t.addStructureObserver([&](const auto &path, auto change) { changes.note(path, change); });
    {
        auto update = t.beginUpdate();
        t.addSignal("/fx/peak", "f");
        t.addAction("/fx/go", "N", [](const auto &) { return true; });
    }
    const auto added = changes.take(t);
    CHECK(added.size() == 1 && added.front().find("peak") != std::string::npos && added.front().find("go") != std::string::npos);
    {
        auto update = t.beginUpdate();
        t.remove("/fx");
        t.addSignal("/fx/new");
    }
    const auto replaced = changes.take(t);
    CHECK(replaced.size() == 1 && replaced.front().find("PATH_CHANGED") != std::string::npos);
    t.removeStructureObserver(watch);

    Destinations<int> d;
    d.addTarget(1);
    d.heard(2);
    d.heard(1);
    std::vector<int> sent;
    d.each(false, [&sent](int e) { sent.push_back(e); });
    CHECK((sent == std::vector<int>{1, 2}));
    sent.clear();
    d.each(true, [&sent](int e) { sent.push_back(e); });
    CHECK((sent == std::vector<int>{1}));
}

static void client()
{
    const auto info = parseHostInfo(R"({"NAME":"x","OSC_PORT":9000,"EXTENSIONS":{"LISTEN":true}})", 5000);
    CHECK(info && info->name == "x" && info->oscPort == 9000 && info->wsPort == 5000 && info->listen);
    CHECK(!parseHostInfo("[]", 1));
    // A device that does not say its OSC port hears OSC on the port of its HTTP side; one that says 0 hears none
    const auto unsaid = parseHostInfo(R"({"NAME":"x"})", 5000), none = parseHostInfo(R"({"OSC_PORT":0})", 5000);
    CHECK(unsaid && unsaid->oscPort == 5000);
    CHECK(none && none->oscPort == 0);

    RemoteNode node;
    node.path = "/a";
    node.type = "i[fT]s";
    node.access = 3;
    const auto w = planWrite(node, {Value(2.6), Value(1), Value(false), Value("hi")});
    CHECK(w.has_value());
    if (w) {
        CHECK_EQ(w->message.types, std::string("i[fF]s"));
        CHECK_EQ(w->told.size(), 4u);
        const ValueList back = fromMessage(w->message);
        CHECK_EQ(back.size(), 4u);
        CHECK(back.size() == 4 && back[0] == Value(std::int64_t(3)) && back[3] == Value("hi"));
    }
    CHECK(!planWrite(node, {Value(1)}));
    node.access = 1;
    CHECK(!planWrite(node, {Value(2.6), Value(1), Value(false), Value("hi")}));
    node.type = "ff";
    CHECK(!planWrite(node, {Vec2{-100, 320}}));
    node.access = 3;
    auto point = planWrite(node, {Vec2{-100, 320}});
    const ValueList expected{-100.f, 320.f};
    CHECK(point && point->message.types == "ff" && point->told == expected);
    CHECK(point && fromMessage(point->message) == expected);
    RemoteNode go;
    go.path = "/go";
    go.access = 2;
    CHECK(isMomentaryAction(go));
    CHECK(planWrite(go, {}).has_value());

    Follow follow;
    CHECK(follow.listen("/a"));
    CHECK(!follow.listen("/a"));
    CHECK_EQ(follow.tick(false).values.size(), 1u);
    int asked = 0, refreshes = 0;
    for (int i = 0; i < 24; ++i) {
        const auto tick = follow.tick(true);
        asked += int(tick.values.size());
        refreshes += tick.refresh;
    }
    CHECK_EQ(asked, 6);
    CHECK_EQ(refreshes, 2);

    HttpResponse chunked;
    const Bytes answer = bytes("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n2\r\nde\r\n0\r\n\r\n");
    HttpResponse::State state = HttpResponse::State::Reading;
    for (std::uint8_t b : answer) state = chunked.add(&b, 1);
    CHECK(state == HttpResponse::State::Done);
    CHECK_EQ(chunked.body(), std::string("abcde"));
    HttpResponse closed;
    CHECK(read(closed, bytes("HTTP/1.0 200 OK\r\n\r\nxy")) == HttpResponse::State::Reading);
    CHECK(closed.end() == HttpResponse::State::Done);
    CHECK_EQ(closed.body(), std::string("xy"));
    HttpResponse bad;
    CHECK(read(bad, bytes("nonsense\r\n\r\n")) == HttpResponse::State::Failed);
    HttpResponse huge;
    CHECK(read(huge, bytes("HTTP/1.1 200 OK\r\nContent-Length: 99999999999999999999\r\n\r\n")) == HttpResponse::State::Failed);
}

// Whatever comes from the network
static void hostile()
{
    tree::Tree t;
    const std::string upgrade = "GET / HTTP/1.1\r\nUpgrade: websocket\r\nSec-WebSocket-Key: x\r\n\r\n";
    const std::string get = "GET /?HOST_INFO HTTP/1.1\r\n\r\n";
    const std::string reply = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n0\r\n\r\n";
    unsigned seed = 3;
    const auto random = [&seed] {
        seed = seed * 1103515245u + 12345u;
        return seed >> 8;
    };
    for (int i = 0; i < 5000; ++i) {
        Bytes in = bytes(i % 2 ? upgrade : get);
        Bytes frame = websocket::encodeMasked(websocket::Text, bytes(commandJson("LISTEN", "/a")), random());
        if (i % 2) in.insert(in.end(), frame.begin(), frame.end());
        Bytes out = bytes(reply);
        for (int k = 0; k < 3; ++k) {
            in[random() % in.size()] = std::uint8_t(random());
            out[random() % out.size()] = std::uint8_t(random());
        }
        ServerConnection c;
        const std::size_t half = random() % in.size();
        c.receive(in.data(), half, t, ServerSettings(), true);
        c.receive(in.data() + half, in.size() - half, t, ServerSettings(), true);
        HttpResponse r;
        r.add(out.data(), random() % out.size());
        r.end();
        websocket::Frame f;
        websocket::decodeFromServer(in, 1 << 16, f);
        parseHostInfo(std::string(out.begin(), out.end()), 1);
        saysTreeChanged(std::string(in.begin(), in.end()));
    }
    ServerConnection flood;
    const Bytes endless(kMaxRequestBytes + 1, 'a');
    CHECK(feed(flood, endless, t).close);
}

// A large chunked answer that arrives in small packets is read once, not again from its start at every packet (that took seconds)
static void aLargeChunkedAnswerIsLinear()
{
    std::string wire = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n";
    std::string expected;
    const std::string piece(100, 'x');
    while (expected.size() < (4u << 20)) {
        wire += "64\r\n" + piece + "\r\n";
        expected += piece;
    }
    wire += "0\r\n\r\n";
    const auto begin = std::chrono::steady_clock::now();
    HttpResponse r;
    HttpResponse::State state = HttpResponse::State::Reading;
    for (std::size_t at = 0; at < wire.size() && state == HttpResponse::State::Reading; at += 1460)
        state = r.add(reinterpret_cast<const std::uint8_t *>(wire.data()) + at, std::min<std::size_t>(1460, wire.size() - at));
    CHECK(state == HttpResponse::State::Done && r.body() == expected);
    CHECK(std::chrono::steady_clock::now() - begin < std::chrono::seconds(5)); // well under a second; quadratic, it was tens of seconds under a sanitizer
}

int main()
{
    aLargeChunkedAnswerIsLinear();
    hostile();
    server();
    client();
    return pxs_test::finish("oscquery_session");
}
