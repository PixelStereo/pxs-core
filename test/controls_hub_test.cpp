// The hub of a controls page, with no sockets: bytes in, bytes out, time given. What it must keep: the code, the lock, the origin, the
// idle connections, the frames' size, and the protocol of the page.
#include <pxs/core/controls/hub.h>
#include <pxs/core/websocket/frame.h>

#include "check.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <nlohmann/json.hpp>
#include <set>

using namespace pxs::core::controls;
namespace websocket = pxs::core::websocket;
using Json = nlohmann::json;
using Bytes = std::vector<std::uint8_t>;
using Kind = Control::Kind;

namespace {

struct FakeBackend : Backend {
    std::vector<Control> list;
    std::uint64_t rev = 1, nextId = 100;
    std::vector<std::string> calls;
    std::optional<FilterTrace> trace;

    std::vector<Control> controls() const override { return list; }
    std::optional<Control> control(std::uint64_t id) const override
    {
        for (const Control &c : list)
            if (c.id == id) return c;
        return std::nullopt;
    }
    Control *at(std::uint64_t id)
    {
        for (Control &c : list)
            if (c.id == id) return &c;
        return nullptr;
    }
    std::uint64_t revision() const override { return rev; }
    std::string title() const override { return "Show"; }
    bool setValue(std::uint64_t id, double v) override
    {
        Control *c = at(id);
        if (!c) return false;
        calls.push_back("set " + std::to_string(id) + " " + std::to_string(static_cast<int>(v * 100)));
        c->value = v;
        return true;
    }
    bool setPoint(std::uint64_t id, double x, double y) override
    {
        Control *c = at(id);
        if (!c) return false;
        c->value = x, c->value2 = y;
        calls.push_back("point");
        return true;
    }
    std::vector<double> lastPoints;
    bool setPoints(std::uint64_t, const std::vector<double> &xy) override
    {
        lastPoints = xy;
        calls.push_back("points");
        return true;
    }
    bool setMulti(std::uint64_t, const std::vector<double> &) override
    {
        calls.push_back("multi");
        return true;
    }
    bool setAdsr(std::uint64_t, const std::array<double, 4> &) override
    {
        calls.push_back("adsr");
        return true;
    }
    bool setColor(std::uint64_t id, double r, double g, double b) override
    {
        Control *c = at(id);
        if (!c) return false;
        c->rgb = {r, g, b};
        calls.push_back("color");
        return true;
    }
    bool setText(std::uint64_t id, const std::string &words) override
    {
        Control *c = at(id);
        if (!c) return false;
        c->text = words;
        calls.push_back("text " + std::to_string(words.size()));
        return true;
    }
    bool setLayouts(const std::unordered_map<std::uint64_t, std::array<int, 4>> &places) override
    {
        bool any = false;
        for (Control &c : list) {
            const auto p = places.find(c.id);
            if (p == places.end()) continue;
            c.gx = p->second[0], c.gy = p->second[1], c.gw = p->second[2], c.gh = p->second[3];
            any = true;
        }
        if (any) ++rev;
        return any;
    }
    bool update(std::uint64_t id, const Control &changed) override
    {
        Control *c = at(id);
        if (!c) return false;
        *c = changed;
        ++rev;
        return true;
    }
    bool remove(std::uint64_t id) override
    {
        const auto it = std::find_if(list.begin(), list.end(), [id](const Control &c) { return c.id == id; });
        if (it == list.end()) return false;
        list.erase(it);
        ++rev;
        return true;
    }
    std::uint64_t add(const Control &control) override
    {
        Control c = control;
        c.id = nextId++;
        list.push_back(c);
        ++rev;
        return c.id;
    }
    std::optional<FilterTrace> filterTrace(std::uint64_t) const override { return trace; }
    bool reset(std::uint64_t id) override
    {
        calls.push_back("reset " + std::to_string(id));
        return true;
    }
    bool restore(const std::vector<Control> &controls) override
    {
        list = controls;
        ++rev;
        return true;
    }
};

struct FakeDelegate : Delegate {
    std::vector<std::string> events;
    bool show = false, all = false; // all: it takes every message itself
    bool takes(ClientId, const std::string &type, const std::string &) override
    {
        if (all) events.push_back("takes " + type);
        return all;
    }
    bool hasShowPage() const override { return show; }
    bool servePage(const std::string &path, std::string *html, std::string *csp) override
    {
        if (path != "/show" && path != "/") return false;
        *html = "<p>" + path + "</p>";
        *csp = "default-src 'none'";
        return true;
    }
    bool message(ClientId client, const std::string &type, const std::string &) override
    {
        events.push_back("message " + type + " from " + std::to_string(client));
        return type == "desk";
    }
    void tick() override { events.push_back("tick"); }
    void clientGone(ClientId client) override { events.push_back("gone " + std::to_string(client)); }
    void clientsChanged(int n) override { events.push_back("clients " + std::to_string(n)); }
    void layoutEdited() override { events.push_back("layout"); }
    void controlMoved() override { events.push_back("moved"); }
    void pageShown(std::uint64_t id) override { events.push_back("page " + std::to_string(id)); }
    int count(const std::string &e) const { return static_cast<int>(std::count(events.begin(), events.end(), e)); }
};

Bytes bytes(const std::string &s)
{
    return Bytes(s.begin(), s.end());
}
std::string text(const Bytes &b)
{
    return std::string(b.begin(), b.end());
}

struct Rig {
    FakeBackend backend;
    FakeDelegate delegate;
    Hub hub{&backend, &delegate};
    std::int64_t now = 1000;
    std::map<ClientId, Bytes> wire;
    std::set<ClientId> closing;

    Rig()
    {
        hub.setPage("<html>page</html>", "default-src 'none'");
        Control a;
        a.id = 1, a.name = "Level", a.key = "level", a.min = 0, a.max = 10;
        Control b;
        b.id = 2, b.name = "Words", b.key = "words", b.kind = Kind::Text;
        backend.list = {a, b};
    }
    // What a transport does: writes what the hub says, and closes the connection it was told to close
    void pump()
    {
        std::vector<ClientId> toClose;
        for (Out &o : hub.drain()) {
            wire[o.client].insert(wire[o.client].end(), o.bytes.begin(), o.bytes.end());
            if (o.close) {
                closing.insert(o.client);
                toClose.push_back(o.client);
            }
        }
        for (const ClientId id : toClose) hub.closed(id);
    }
    ClientId open(const std::string &peer = "10.0.0.1") { return hub.open(peer, now); }
    void feed(ClientId id, const Bytes &data)
    {
        hub.receive(id, data.data(), data.size(), now);
        pump();
    }
    // One HTTP request on a new connection: what it answered
    std::string http(const std::string &request, const std::string &peer = "10.0.0.1")
    {
        const ClientId id = open(peer);
        feed(id, bytes(request));
        const std::string answer = text(wire[id]);
        return answer;
    }
    static std::string get(const std::string &path, const std::string &extra = std::string())
    {
        return "GET " + path + " HTTP/1.1\r\nHost: 10.0.0.9:8000\r\n" + extra + "\r\n";
    }
    static std::string upgrade(const std::string &path, const std::string &extra = std::string())
    {
        return get(path, "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n" + extra);
    }
    // A WebSocket client; the frames the hub has sent since the last call
    ClientId connect(const std::string &pin = std::string(), const std::string &peer = "10.0.0.1")
    {
        const ClientId id = open(peer);
        feed(id, bytes(upgrade("/ws" + (pin.empty() ? std::string() : "?pin=" + pin))));
        return id;
    }
    std::vector<std::string> texts(ClientId id)
    {
        Bytes &w = wire[id];
        static const std::string end = "\r\n\r\n";
        if (text(w).rfind("HTTP/1.1 101", 0) == 0) {
            const std::size_t at = text(w).find(end);
            w.erase(w.begin(), w.begin() + static_cast<std::ptrdiff_t>(at + 4));
        }
        std::vector<std::string> out;
        websocket::Frame f;
        while (websocket::decodeFromServer(w, std::uint64_t{1} << 24, f) == websocket::DecodeStatus::Frame)
            if (f.opcode == websocket::Text) out.push_back(text(f.payload));
        return out;
    }
    void say(ClientId id, const Json &message)
    {
        const std::string s = message.dump();
        feed(id, websocket::encodeMasked(websocket::Text, bytes(s), 0x12345678u));
    }
    void tick(int ms = 50)
    {
        now += ms;
        hub.tick(now);
        pump();
    }
};

Json last(const std::vector<std::string> &t, const std::string &type)
{
    for (auto it = t.rbegin(); it != t.rend(); ++it) {
        const Json j = Json::parse(*it, nullptr, false);
        if (j.is_object() && j.value("t", "") == type) return j;
    }
    return Json();
}

void pages()
{
    Rig r;
    CHECK(r.http(Rig::get("/info")).find("{\"pin\":false}") != std::string::npos);
    CHECK(r.hub.setPin("1234") && r.http(Rig::get("/info")).find("{\"pin\":true}") != std::string::npos);
    r.hub.setPin("");
    const std::string front = r.http(Rig::get("/"));
    CHECK(front.rfind("HTTP/1.1 200", 0) == 0 && front.find("<p>/</p>") != std::string::npos); // the application's own front page
    const std::string control = r.http(Rig::get("/control"));
    CHECK(control.rfind("HTTP/1.1 200", 0) == 0 && control.find("<html>page</html>") != std::string::npos);
    CHECK(control.find("Content-Security-Policy: default-src 'none'") != std::string::npos &&
          control.find("X-Frame-Options: DENY") != std::string::npos);
    CHECK(r.http(Rig::get("/show")).find("<p>/show</p>") != std::string::npos);
    CHECK(r.http(Rig::get("/nothing")).rfind("HTTP/1.1 404", 0) == 0);
    CHECK(r.http("POST /control HTTP/1.1\r\nHost: x\r\n\r\n").rfind("HTTP/1.1 400", 0) == 0);
    r.delegate.show = false;
    Rig bare; // no front page of the application: / goes to /control
    Hub plain(&bare.backend, nullptr);
    const ClientId id = plain.open("10.0.0.1", 1);
    const std::string req = Rig::get("/");
    plain.receive(id, reinterpret_cast<const std::uint8_t *>(req.data()), req.size(), 1);
    const std::vector<Out> out = plain.drain();
    CHECK(!out.empty() && text(out[0].bytes).rfind("HTTP/1.1 302", 0) == 0 &&
          text(out[0].bytes).find("Location: /control") != std::string::npos && out[0].close);
    { // a head that never ends is cut at 16 KB
        Rig big;
        const ClientId c = big.open();
        big.feed(c, bytes("GET /" + std::string(20000, 'a')));
        CHECK(big.closing.count(c));
    }
}

void codeAndLock()
{
    Rig r;
    r.hub.setPin("secret");
    CHECK(!r.hub.setPin("ab") && !r.hub.setPin("has space") && !r.hub.setPin(std::string(33, 'a')));
    CHECK(Hub::pinValid("abc123") && !Hub::pinValid("abc") && Hub::makePin().size() == 6 && Hub::pinValid(Hub::makePin(12)));
    ClientId bad = r.open();
    r.feed(bad, bytes(Rig::upgrade("/ws?pin=nope")));
    CHECK(text(r.wire[bad]).rfind("HTTP/1.1 403", 0) == 0 && r.closing.count(bad));
    r.feed(r.open(), bytes(Rig::upgrade("/ws")));
    CHECK(r.hub.clientCount() == 0);
    // Eight wrong codes from one address: that address is refused, with the right code too, until the minute is over
    for (int i = 0; i < 6; ++i) r.feed(r.open(), bytes(Rig::upgrade("/ws?pin=wrong")));
    const ClientId locked = r.open();
    r.feed(locked, bytes(Rig::upgrade("/ws?pin=secret")));
    CHECK(text(r.wire[locked]).rfind("HTTP/1.1 429", 0) == 0 && text(r.wire[locked]).find("Retry-After: 60") != std::string::npos);
    const ClientId other = r.connect("secret", "10.0.0.2"); // another address is not
    CHECK(r.hub.clientCount() == 1 && text(r.wire[other]).rfind("HTTP/1.1 101", 0) == 0);
    r.now += Hub::kLockMs + 1;
    const ClientId later = r.connect("secret");
    CHECK(r.hub.clientCount() == 2 && text(r.wire[later]).rfind("HTTP/1.1 101", 0) == 0);
    // A right code puts the count of wrong ones back to nothing: seven, one right, seven again is not a lock
    for (int i = 0; i < 7; ++i) r.feed(r.open("10.0.0.6"), bytes(Rig::upgrade("/ws?pin=wrong")));
    CHECK(text(r.wire[r.connect("secret", "10.0.0.6")]).rfind("HTTP/1.1 101", 0) == 0);
    for (int i = 0; i < 7; ++i) r.feed(r.open("10.0.0.6"), bytes(Rig::upgrade("/ws?pin=wrong")));
    CHECK(text(r.wire[r.connect("secret", "10.0.0.6")]).rfind("HTTP/1.1 101", 0) == 0);
    // Wrong codes are forgotten after a minute: an address that comes back is not counted from the ones of the day before
    for (int i = 0; i < 7; ++i) r.feed(r.open("10.0.0.7"), bytes(Rig::upgrade("/ws?pin=wrong")));
    r.now += Hub::kLockMs + 1;
    r.feed(r.open("10.0.0.7"), bytes(Rig::upgrade("/ws?pin=wrong")));
    CHECK(text(r.wire[r.connect("secret", "10.0.0.7")]).rfind("HTTP/1.1 101", 0) == 0);
    // A code with an escape in it is read as it was typed
    r.hub.setPin("a1b2c3");
    CHECK(text(r.wire[r.connect("a%31b2c3", "10.0.0.3")]).rfind("HTTP/1.1 101", 0) == 0);
}

void origin()
{
    Rig r;
    ClientId other = r.open();
    r.feed(other, bytes(Rig::upgrade("/ws", "Origin: http://evil.example\r\n")));
    CHECK(text(r.wire[other]).rfind("HTTP/1.1 403", 0) == 0); // a page of another site is not let in
    ClientId same = r.open();
    r.feed(same, bytes(Rig::upgrade("/ws", "Origin: http://10.0.0.9:8000\r\n")));
    CHECK(text(r.wire[same]).rfind("HTTP/1.1 101", 0) == 0);
    // With no code, a name its owner can point here is not let in, although the page and the host agree (DNS rebinding)
    const auto answerTo = [](const std::string &host, const std::string &pin) {
        Rig fresh;
        fresh.hub.setPin(pin);
        const std::string query = pin.empty() ? std::string() : "?pin=" + pin;
        return fresh
            .http("GET /ws" + query + " HTTP/1.1\r\nHost: " + host + "\r\nOrigin: http://" + host +
                  "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n")
            .substr(0, 12);
    };
    for (const char *host : {"10.0.0.9:8000", "[fe80::1]:8000", "localhost:8000", "show-mac:8000", "Show-Mac.local:8000", "a.localhost"})
        CHECK(answerTo(host, "") == "HTTP/1.1 101");
    for (const char *host : {"evil.example:8000", "10.0.0.9.evil.example", "127.0.0.1.evil.example:8000", "local.evil.example", ".local"})
        CHECK(answerTo(host, "") == "HTTP/1.1 403");
    CHECK(answerTo("show.lan:8000", "secret") == "HTTP/1.1 101"); // the code is asked: any name of the machine will do
    ClientId path = r.open();
    r.feed(path, bytes(Rig::upgrade("/elsewhere")));
    CHECK(text(r.wire[path]).rfind("HTTP/1.1 403", 0) == 0);
    // The WebSockets are at most Hub::kMaxClients, the connections twice that
    Rig full;
    for (int i = 0; i < Hub::kMaxClients; ++i) full.connect();
    CHECK(full.hub.clientCount() == Hub::kMaxClients);
    const ClientId more = full.open();
    full.feed(more, bytes(Rig::upgrade("/ws")));
    CHECK(text(full.wire[more]).rfind("HTTP/1.1 429", 0) == 0);
    for (int i = 0; i < Hub::kMaxClients; ++i) CHECK(full.open() != 0 || i >= 0);
    CHECK(full.open() == 0);
}

void idle()
{
    Rig r;
    std::vector<ClientId> silent;
    silent.reserve(31);
    for (int i = 0; i < 31; ++i) silent.push_back(r.open());
    const ClientId live = r.connect(); // 32 connections: the table is full
    CHECK(live != 0 && r.open() == 0 && r.hub.clientCount() == 1);
    r.tick(9000);
    CHECK(r.closing.empty());
    r.tick(1100); // ten seconds: the ones that said nothing are cut, the WebSocket is not
    for (const ClientId id : silent) CHECK(r.closing.count(id) == 1);
    CHECK(r.closing.count(live) == 0 && r.hub.clientCount() == 1);
    CHECK(r.open() != 0); // their places are free again
    r.hub.setIdleTimeout(100);
    const ClientId quick = r.open();
    r.tick(150);
    CHECK(r.closing.count(quick) == 1);
}

void frameLimits()
{
    Rig r;
    const ClientId id = r.connect();
    r.say(id, Json{{"t", "set"}, {"id", "1"}, {"v", 3}});
    CHECK(!r.closing.count(id));
    r.say(id, Json{{"t", "undo"}, {"pad", std::string(5000, 'x')}}); // above the 4 KB a message may be
    CHECK(r.closing.count(id) == 1);
    const ClientId raised = r.connect();
    r.hub.setMaxFrame(std::uint64_t{1} << 16);
    r.say(raised, Json{{"t", "undo"}, {"pad", std::string(5000, 'x')}});
    CHECK(!r.closing.count(raised));
    const ClientId unmasked = r.connect();
    r.feed(unmasked, websocket::encode(websocket::Text, bytes("{}"))); // a client's frame is masked
    CHECK(r.closing.count(unmasked) == 1);
    const ClientId ping = r.connect();
    r.texts(ping);
    r.feed(ping, websocket::encodeMasked(websocket::Ping, bytes("hi"), 7u));
    CHECK(!r.wire[ping].empty() && (r.wire[ping][0] & 0x0F) == websocket::Pong);
    const ClientId bye = r.connect();
    r.feed(bye, websocket::encodeMasked(websocket::Close, Bytes(), 7u));
    CHECK(r.closing.count(bye) == 1);
}

void protocol()
{
    Rig r;
    r.hub.setMaxFrame(std::uint64_t{1} << 16); // a message of 5000 characters below
    const ClientId a = r.connect();
    const std::vector<std::string> first = r.texts(a);
    const Json controls = last(first, "controls");
    CHECK(controls.is_object() && controls["list"].size() == 2 && controls["title"] == "Show" && controls["list"][0]["id"] == "1");
    CHECK(controls.contains("filters") && controls["inspector"] == "always" && controls["nameParts"] == 2);
    CHECK(r.delegate.count("clients 1") == 1);

    // What the page sets goes to the application, and what the application changes goes back
    r.say(a, Json{{"t", "set"}, {"id", "1"}, {"v", 4.5}});
    CHECK(r.backend.calls.back() == "set 1 450" && r.delegate.count("moved") == 1);
    r.tick();
    const Json values = last(r.texts(a), "values");
    CHECK(values.is_object() && values["v"]["1"] == 4.5 && !values["v"].contains("2"));
    r.tick();
    CHECK(r.texts(a).empty()); // nothing changed: nothing said
    r.backend.at(2)->text = "hello \xC3\xA9";
    r.tick();
    CHECK(last(r.texts(a), "values")["v"]["2"] == "hello \xC3\xA9"); // words go as words
    r.say(a, Json{{"t", "text"}, {"id", "2"}, {"v", std::string(5000, 'x')}});
    CHECK(r.backend.calls.back() == "text 4096");
    r.say(a, Json{{"t", "set"}, {"id", "1"}, {"v", "nope"}});
    r.say(a, Json{{"t", "set"}, {"id", 1}, {"v", 2}}); // an id is a string
    r.say(a, Json{{"t", "color"}, {"id", "1"}, {"rgb", {1, 0.5}}});
    CHECK(r.backend.calls.back() == "text 4096"); // none of those
    r.say(a, Json{{"t", "color"}, {"id", "1"}, {"rgb", {1, 0.5, 0.25}}});
    CHECK(r.backend.calls.back() == "color");
    r.say(a, Json{{"t", "reset"}, {"id", "1"}});
    CHECK(r.backend.calls.back() == "reset 1");

    // A client that says things too fast is not heard past 300
    const ClientId fast = r.connect();
    const std::size_t before = r.backend.calls.size();
    for (int i = 0; i < 400; ++i) r.say(fast, Json{{"t", "set"}, {"id", "1"}, {"v", i % 10}});
    CHECK(r.backend.calls.size() - before <= 300 && r.backend.calls.size() - before > 250);

    // The budget fills again: 300 a second, 15 at each tick
    r.say(fast, Json{{"t", "set"}, {"id", "1"}, {"v", 1}});
    const std::size_t spent = r.backend.calls.size();
    r.say(fast, Json{{"t", "set"}, {"id", "1"}, {"v", 2}});
    CHECK(r.backend.calls.size() == spent);
    r.tick(); // one tick gives 15 back: the value it ended on is taken first
    CHECK(r.backend.calls.size() == spent + 1 && r.backend.calls.back() == "set 1 200");
    for (int i = 0; i < 100; ++i) r.say(fast, Json{{"t", "set"}, {"id", "1"}, {"v", 2}});
    CHECK(r.backend.calls.size() == spent + 15); // and never more than 15 for a tick
    for (int i = 0; i < 20; ++i) r.tick();
    r.say(fast, Json{{"t", "set"}, {"id", "1"}, {"v", 3}});
    CHECK(r.backend.calls.back() == "set 1 300");

    // A message of the application's own goes to its delegate
    r.say(a, Json{{"t", "desk"}});
    CHECK(r.delegate.count("message desk from " + std::to_string(a)) == 1);
    r.hub.sendText(a, "{\"t\":\"catalog\"}");
    r.pump();
    CHECK(last(r.texts(a), "catalog").is_object());
    r.hub.leaveControls(a);
    r.backend.rev++;
    r.tick();
    CHECK(last(r.texts(a), "controls").is_null()); // a desk has pages of its own
    CHECK(!last(r.texts(fast), "controls").is_null());
}

void editing()
{
    Rig r;
    const ClientId a = r.connect(), b = r.connect();
    r.texts(a), r.texts(b);
    // A tile is shaped on the page: every other client is sent the list again
    r.say(a, Json{{"t", "edit"}, {"id", "1"}, {"props", {{"name", "Gain"}, {"max", 99}}}});
    CHECK(r.backend.at(1)->name == "Gain" && r.backend.at(1)->max == 99 && r.delegate.count("layout") == 1);
    r.tick();
    CHECK(last(r.texts(b), "controls")["list"][0]["name"] == "Gain");
    r.say(a, Json{{"t", "edit"}, {"id", "1"}, {"props", {{"name", "Gain 2"}}}}); // the same thing again in a row: one step of undo
    r.say(a, Json{{"t", "undo"}});
    CHECK(r.backend.at(1)->name == "Level");
    r.say(a, Json{{"t", "redo"}});
    CHECK(r.backend.at(1)->name == "Gain 2");
    r.say(a, Json{{"t", "undo"}});
    r.say(a, Json{{"t", "undo"}}); // nothing before it
    r.say(a, Json{{"t", "layout"}, {"items", {{"1", {{"x", 50}, {"y", 2}, {"w", 3}, {"h", 4}}}, {"zz", {{"x", 1}}}}}});
    CHECK(r.backend.at(1)->gx == 50 && r.backend.at(1)->gw == 3);
    r.say(a, Json{{"t", "undo"}}); // a layout is a step of undo
    CHECK(r.backend.at(1)->gx == 0 && r.backend.at(1)->gw == 0);
    r.say(a, Json{{"t", "redo"}});
    CHECK(r.backend.at(1)->gx == 50);
    r.say(a, Json{{"t", "remove"}, {"id", "2"}});
    CHECK(r.backend.list.size() == 1);
    r.say(a, Json{{"t", "undo"}});
    CHECK(r.backend.list.size() == 2);
    // Copy, paste, cut
    r.say(a, Json{{"t", "copy"}, {"ids", {"1"}}});
    r.say(a, Json{{"t", "paste"}, {"page", "0"}});
    CHECK(r.backend.list.size() == 3 && r.backend.list.back().id >= 100 && r.backend.list.back().name == "Level");
    r.say(a, Json{{"t", "cut"}, {"ids", {"1", "2"}}});
    CHECK(r.backend.list.size() == 1);
    r.say(b, Json{{"t", "paste"}, {"page", "0"}}); // the clipboard is the hub's, for every client
    CHECK(r.backend.list.size() == 3);
    const std::string first = std::to_string(r.backend.list[0].id), second = std::to_string(r.backend.list[1].id);
    r.say(a, Json{{"t", "remove"}, {"ids", {first, second, "x"}}});
    CHECK(r.backend.list.size() == 1);
    { // at most 256 ids in one message
        Rig many;
        many.hub.setMaxFrame(std::uint64_t{1} << 20);
        many.backend.list.clear();
        Json ids = Json::array();
        for (int i = 1; i <= 300; ++i) {
            Control c;
            c.id = static_cast<std::uint64_t>(i);
            many.backend.list.push_back(c);
            ids.push_back(std::to_string(i));
        }
        const ClientId m = many.connect();
        many.say(m, Json{{"t", "remove"}, {"ids", ids}});
        CHECK(many.backend.list.size() == 300 - 256);
    }
    r.say(a, Json{{"t", "physicsWidget"}, {"id", "9"}, {"key", "friction"}});
    CHECK(r.backend.list.size() == 1); // no such control
    Control slider;
    slider.id = 7, slider.name = "Fader", slider.key = "fader";
    r.backend.list.push_back(slider);
    r.say(a, Json{{"t", "physicsWidget"}, {"id", "7"}, {"key", "friction"}});
    CHECK(r.backend.list.size() == 3 && r.backend.list.back().physTarget == 7 && r.backend.list.back().widget == "knob");
    r.hub.setPageOptions("onDemand", "encoder");
    r.tick();
    CHECK(last(r.texts(a), "controls")["inspector"] == "onDemand");
}

void pagesShared()
{
    Rig r;
    const ClientId a = r.connect(), b = r.connect();
    r.texts(a), r.texts(b);
    r.say(a, Json{{"t", "showPage"}, {"id", "5"}});
    CHECK(r.hub.currentPage() == 0); // each client has its own page until the page is shared
    r.hub.setSharedPage(true);
    r.say(a, Json{{"t", "showPage"}, {"id", "5"}});
    CHECK(r.hub.currentPage() == 5 && r.delegate.count("page 5") == 1);
    CHECK(last(r.texts(b), "page")["id"] == "5");
    r.hub.setCurrentPage(6);
    r.pump();
    CHECK(last(r.texts(a), "page")["id"] == "6");
    r.tick();
    const Json again = last(r.texts(b), "controls");
    CHECK(again.is_object() && again["page"] == "6");
    r.hub.setDefaultSizes(R"({"vfader":[2,5],"big":[99,99],"bad":[1],"x":["a","b"]})");
    r.tick();
    const Json sizes = last(r.texts(a), "controls")["sizes"];
    CHECK(sizes["vfader"] == Json::array({2, 5}) && sizes["big"] == Json::array({12, 40}) && !sizes.contains("bad") &&
          sizes["x"] == Json::array({1, 1}));
    r.hub.setNameParts(9);
    r.tick();
    CHECK(last(r.texts(a), "controls")["nameParts"] == 4);
}

void watching()
{
    Rig r;
    const ClientId a = r.connect();
    r.texts(a);
    r.backend.trace = FilterTrace{0.5, {0.25, 0.75}};
    r.tick();
    CHECK(last(r.texts(a), "stages").is_null()); // not watched
    r.say(a, Json{{"t", "watch"}, {"id", "1"}});
    r.tick();
    const Json stages = last(r.texts(a), "stages");
    CHECK(stages["id"] == "1" && stages["in"] == 0.5 && stages["v"].size() == 2);
    r.tick();
    CHECK(last(r.texts(a), "stages").is_null()); // said once, until it changes
    r.backend.trace = FilterTrace{0.6, {0.25, 0.75}};
    r.tick();
    CHECK(last(r.texts(a), "stages")["in"] == 0.6);
}

void physics()
{
    Rig r;
    Control s;
    s.id = 3, s.name = "Spring", s.key = "spring", s.min = 0, s.max = 10;
    s.physics.mode = pxs::core::physics::Settings::MassSpring;
    s.physics.tension = 200;
    r.backend.list.push_back(s);
    CHECK(r.backend.list.back().moving());
    const ClientId a = r.connect();
    CHECK(!r.hub.physicsActive());
    r.say(a, Json{{"t", "set"}, {"id", "3"}, {"v", 8}});
    CHECK(r.hub.physicsActive() && r.delegate.count("moved") == 1);
    CHECK(r.backend.calls.empty()); // the hand says where it should go, not where it is: the physics brings it there
    double at = 0;
    for (int i = 0; i < 200 && r.hub.physicsActive(); ++i) {
        r.now += 16;
        r.hub.stepPhysics(r.now);
        at = r.backend.at(3)->value;
        if (i == 5) r.say(a, Json{{"t", "rel"}, {"id", "3"}});
    }
    CHECK(!r.backend.calls.empty() && at > 0);
    // Held, and the hand rests: it is not let go while the page says it is there
    r.say(a, Json{{"t", "set"}, {"id", "3"}, {"v", 5}});
    for (int second = 0; second < 8; ++second) {
        r.say(a, Json{{"t", "hb"}, {"ids", {"3"}}});
        for (int i = 0; i < 62; ++i) r.hub.stepPhysics(r.now += 16);
        CHECK(r.hub.physicsActive());
    }
    r.say(a, Json{{"t", "hb"}});
    r.say(a, Json{{"t", "hb"}, {"ids", {3, "none", "99"}}});
    // And then the hand is gone without a word
    CHECK(r.hub.physicsActive());
    r.now += 5000;
    for (int i = 0; i < 2000 && r.hub.physicsActive(); ++i) {
        r.now += 16;
        r.hub.stepPhysics(r.now);
    }
    CHECK(!r.hub.physicsActive());
    // Home: let go, it goes back to its default
    r.backend.at(3)->physics.home = true;
    r.backend.at(3)->def = 2;
    r.say(a, Json{{"t", "set"}, {"id", "3"}, {"v", 9}});
    for (int i = 0; i < 2000 && r.hub.physicsActive(); ++i) {
        r.now += 16;
        r.hub.stepPhysics(r.now);
        if (i == 60) r.say(a, Json{{"t", "rel"}, {"id", "3"}});
    }
    CHECK(!r.hub.physicsActive() && std::abs(r.backend.at(3)->value - 2) < 0.1);
    // A control that has no physics is set straight
    r.say(a, Json{{"t", "set"}, {"id", "1"}, {"v", 2}});
    CHECK(r.backend.calls.back() == "set 1 200");
}

void reset()
{
    Rig r;
    r.hub.setPin("secret");
    for (int i = 0; i < 8; ++i) r.feed(r.open(), bytes(Rig::upgrade("/ws?pin=wrong")));
    CHECK(text(r.wire[r.connect("secret")]).rfind("HTTP/1.1 429", 0) == 0); // locked
    r.hub.setPin("");
    const ClientId a = r.connect("", "10.0.0.2");
    r.say(a, Json{{"t", "set"}, {"id", "1"}, {"v", 1}});
    r.hub.reset();
    CHECK(r.hub.clientCount() == 0 && r.delegate.count("gone " + std::to_string(a)) == 1 && !r.hub.physicsActive());
    CHECK(text(r.wire[r.connect("", "10.0.0.1")]).rfind("HTTP/1.1 101", 0) == 0); // the lock is forgotten with the rest
}

void gone()
{
    Rig r;
    const ClientId a = r.connect();
    r.hub.closed(a);
    CHECK(r.hub.clientCount() == 0 && r.delegate.count("gone " + std::to_string(a)) == 1 && r.delegate.count("clients 0") == 1);
    r.hub.receive(a, reinterpret_cast<const std::uint8_t *>("x"), 1, r.now); // what comes after is nothing
    r.say(a, Json{{"t", "undo"}});
    CHECK(r.hub.drain().empty());
    r.hub.sendText(a, "{}");
    CHECK(r.hub.drain().empty());
}

} // namespace

// A phone that loses the network with a finger on a button: the button is let go for it
// A phone out of the Wi-Fi's reach: its connection stays, its hand does not
void aButtonOfAClientThatIsSilent()
{
    Rig r;
    Control fog;
    fog.id = 3, fog.name = "Fog", fog.key = "fog", fog.kind = Kind::Button;
    r.backend.list.push_back(fog);
    const auto value = [&r] { return r.backend.at(3)->value; };
    const auto press = [&r](ClientId c) { r.say(c, {{"t", "set"}, {"id", "3"}, {"v", 1}}); };
    const auto seconds = [&r](int n, const std::vector<ClientId> &awake) {
        for (int i = 0; i < n; ++i) {
            for (const ClientId c : awake) r.say(c, {{"t", "hb"}, {"ids", {"3"}}});
            r.tick(1000);
        }
    };
    const ClientId a = r.connect(), b = r.connect();
    press(a);
    r.say(a, {{"t", "set"}, {"id", "1"}, {"v", 5}});
    seconds(10, {a});
    CHECK(value() == 1);
    press(b);
    seconds(10, {b}); // a is gone, b still presses
    CHECK(value() == 1);
    seconds(3, {});
    CHECK(value() == 1);
    seconds(3, {});
    CHECK(value() == 0);
    CHECK(r.backend.at(1)->value == 5); // a level stays where it was put
    seconds(2, {a, b});
    CHECK(value() == 0); // the page says it is held, but it was let go: only a press starts it
}

void aButtonOfAClientThatIsGone()
{
    Rig r;
    Control fog, lamp;
    fog.id = 3, fog.name = "Fog", fog.key = "fog", fog.kind = Kind::Button;
    lamp.id = 4, lamp.name = "Lamp", lamp.key = "lamp", lamp.kind = Kind::Toggle;
    r.backend.list.push_back(fog);
    r.backend.list.push_back(lamp);
    const auto value = [&r](std::uint64_t id) { return r.backend.at(id)->value; };
    const auto set = [&r](ClientId c, int id, double v) { r.say(c, {{"t", "set"}, {"id", std::to_string(id)}, {"v", v}}); };
    const ClientId a = r.connect(), b = r.connect();
    set(a, 3, 1);
    set(a, 4, 1);
    set(a, 1, 5);
    set(b, 3, 1);
    r.hub.closed(a);
    CHECK(value(3) == 1);                  // the other phone presses it too
    CHECK(value(4) == 1 && value(1) == 5); // a switch and a level stay where they were put
    r.hub.closed(b);
    CHECK(value(3) == 0);
    // Let go in time, then set by something else: not touched
    const ClientId c = r.connect();
    set(c, 3, 1);
    set(c, 3, 0);
    r.say(c, {{"t", "rel"}, {"id", "3"}});
    r.backend.setValue(3, 1);
    r.hub.closed(c);
    CHECK(value(3) == 1);
}

// A phone whose network comes back sends all it had kept at once, more than the hub takes in a second: where the hand ended is what stays
void theLastWordOfABurst()
{
    Rig r;
    Control fog;
    fog.id = 3, fog.name = "Fog", fog.key = "fog", fog.kind = Kind::Button;
    r.backend.list.push_back(fog);
    const auto value = [&r](std::uint64_t id) { return r.backend.at(id)->value; };
    const auto set = [&r](ClientId c, int id, double v) { r.say(c, {{"t", "set"}, {"id", std::to_string(id)}, {"v", v}}); };
    const ClientId a = r.connect();
    set(a, 3, 1);
    for (int i = 1; i <= 400; ++i) set(a, 1, i / 400.0);
    set(a, 3, 0);
    r.say(a, {{"t", "rel"}, {"id", "3"}});
    CHECK(r.backend.calls.size() <= 301); // no more than a second's worth at once
    for (int i = 0; i < 4; ++i) r.tick();
    CHECK(value(3) == 0);
    CHECK(value(1) == 1);
    // Let go: what sets it later is not undone when the phone leaves
    r.backend.setValue(3, 1);
    r.hub.closed(a);
    CHECK(value(3) == 1);
    // After a long flood, the hand is heard again at once, not after as long as the flood
    const ClientId b = r.connect();
    for (int i = 0; i < 5000; ++i) set(b, 1, 0.25);
    for (int i = 0; i < 4; ++i) r.tick();
    set(b, 1, 0.75);
    r.tick();
    CHECK(value(1) == 0.75);
    // Two fingers on a pad whose points have a physics: each one's last word is kept, a message names the point its finger moves
    Control pad;
    pad.id = 4, pad.name = "Pad", pad.key = "pad", pad.kind = Kind::Points, pad.count = 2;
    pad.points = {{0, 0}, {0, 0}};
    pad.physics.mode = pxs::core::physics::Settings::Interpolate, pad.physics.rate = 60;
    r.backend.list.push_back(pad);
    for (int i = 0; i < 400; ++i) set(b, 1, 0.75);
    r.say(b, {{"t", "points"}, {"id", "4"}, {"v", {1, 1, 0, 0}}, {"h", {0}}});
    r.say(b, {{"t", "points"}, {"id", "4"}, {"v", {0, 0, 0.5, 0.5}}, {"h", {1}}});
    for (int i = 0; i < 4; ++i) r.tick();
    for (int i = 0; i < 100; ++i) r.hub.stepPhysics(r.now += 16);
    CHECK(r.backend.lastPoints == std::vector<double>({1, 1, 0.5, 0.5}));
    // What is not a value set by a hand is dropped past the limit, as before
    for (int i = 0; i < 400; ++i) set(b, 1, 0.5);
    r.say(b, {{"t", "remove"}, {"id", "3"}});
    for (int i = 0; i < 4; ++i) r.tick();
    CHECK(r.backend.at(3) != nullptr);
}

// An application with its own engine takes the messages, those past the limit included; a silent client is asked, then dropped
void theApplicationsOwn()
{
    Rig r;
    r.delegate.all = true;
    r.hub.setMaxClients(2);
    r.hub.setPingInterval(1000);
    r.hub.setSharedPage(true);
    const ClientId a = r.connect(), b = r.connect();
    CHECK(text(r.wire[r.connect()]).find(" 429 ") != std::string::npos);
    r.say(a, {{"t", "set"}, {"id", "1"}, {"v", 5}});
    r.say(a, {{"t", "undo"}});
    CHECK(r.backend.calls.empty() && r.delegate.count("takes set") == 1 && r.delegate.count("takes undo") == 1);
    r.hub.leaveControls(b);
    r.texts(a), r.texts(b);
    r.hub.setCurrentPage(7);
    r.pump();
    CHECK(r.texts(a).size() == 1 && r.texts(b).empty());
    r.tick(1000); // both are asked
    r.feed(a, websocket::encodeMasked(websocket::Pong, Bytes(), 1u));
    r.tick(1000);
    CHECK(!r.closing.count(a) && r.closing.count(b));
}

int main()
{
    theApplicationsOwn();
    theLastWordOfABurst();
    aButtonOfAClientThatIsGone();
    aButtonOfAClientThatIsSilent();
    pages();
    codeAndLock();
    origin();
    idle();
    frameLimits();
    protocol();
    editing();
    pagesShared();
    watching();
    physics();
    reset();
    gone();
    return pxs_test::finish("controls_hub");
}
