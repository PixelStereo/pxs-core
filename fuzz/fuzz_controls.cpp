#include <pxs/core/controls/hub.h>
#include <pxs/core/controls/list.h>
#include <pxs/core/websocket/frame.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>

// Bytes drive the hub of a controls page as phones would: connections that come, say anything (raw bytes, or messages of the protocol with
// numbers of every kind), and go, over the real list of controls. Nothing may crash; every number stays within its control's range, every
// id is one control's, and what a client is sent is whole frames.
namespace {

using namespace pxs::core;
using namespace pxs::core::controls;

struct Reader {
    const std::uint8_t *p;
    std::size_t n;
    int next() { return n ? (n--, *p++) : 0; }
    bool more() const { return n > 0; }
    std::string text(std::size_t most)
    {
        const std::size_t size = std::min(std::min<std::size_t>(std::size_t(next()) * 4, most), n);
        std::string out(reinterpret_cast<const char *>(p), size);
        p += size;
        n -= size;
        return out;
    }
};

class ListBackend : public Backend {
public:
    std::vector<Control> list;
    std::uint64_t nextId = 1, rev = 1;
    KeyFn key = [](const std::string &, const std::vector<std::string> &, int index) { return "c" + std::to_string(index); };

    bool shaped(bool changed) { return changed ? (++rev, true) : false; }
    std::vector<Control> controls() const override { return list; }
    std::optional<Control> control(std::uint64_t id) const override
    {
        const Control *c = find(list, id);
        return c ? std::optional<Control>(*c) : std::nullopt;
    }
    std::uint64_t revision() const override { return rev; }
    std::string title() const override { return {}; }
    bool setValue(std::uint64_t id, double v) override { return setPhysics(list, id, v) || controls::setValue(list, id, v, {}); }
    bool setPoint(std::uint64_t id, double x, double y) override { return controls::setPoint(list, id, x, y, {}); }
    bool setPoints(std::uint64_t id, const std::vector<double> &xy) override { return controls::setPoints(list, id, xy, {}); }
    bool setMulti(std::uint64_t id, const std::vector<double> &v) override { return controls::setMulti(list, id, v, {}); }
    bool setAdsr(std::uint64_t id, const std::array<double, 4> &v) override { return controls::setAdsr(list, id, v, {}); }
    bool setColor(std::uint64_t id, double r, double g, double b) override
    {
        Control *c = find(list, id);
        return c && c->kind == Control::Kind::Color && controls::setColor(*c, r, g, b, {});
    }
    bool setText(std::uint64_t id, const std::string &words) override
    {
        Control *c = find(list, id);
        return c && c->kind == Control::Kind::Text && (c->text = words, true);
    }
    bool setLayouts(const std::unordered_map<std::uint64_t, std::array<int, 4>> &places) override
    {
        return shaped(controls::setLayouts(list, places));
    }
    bool update(std::uint64_t id, const Control &changed) override { return shaped(controls::update(list, id, changed, key).found); }
    bool remove(std::uint64_t id) override { return shaped(controls::remove(list, id)); }
    std::uint64_t add(const Control &c) override
    {
        const std::uint64_t id = controls::add(list, nextId, c, key);
        shaped(id != 0);
        return id;
    }
    bool restore(const std::vector<Control> &before) override
    {
        list = before;
        return shaped(true);
    }
};

// A number as a page, or whoever plays one, may write it
std::string number(Reader &in)
{
    static const char *const special[] = {"0",     "-1",   "1e308", "-1e308", "1e-308", "null", "\"x\"", "9007199254740993",
                                          "1e999", "true", "0.5"};
    const int k = in.next();
    return k < 11 ? special[k] : std::to_string(double(k - 128) / 16);
}

std::string numbers(Reader &in, int most)
{
    std::string out = "[";
    for (int i = 0, n = in.next() % (most + 1); i < n; ++i) out += (i ? "," : "") + number(in);
    return out + "]";
}

std::string message(Reader &in)
{
    const std::string id = "\"id\":\"" + std::to_string(in.next() % 16) + "\"";
    switch (in.next() % 18) {
    case 0: return R"({"t":"set",)" + id + ",\"v\":" + number(in) + "}";
    case 1: return R"({"t":"point",)" + id + ",\"xy\":" + numbers(in, 3) + "}";
    case 2: return R"({"t":"points",)" + id + ",\"v\":" + numbers(in, 40) + ",\"h\":" + numbers(in, 3) + "}";
    case 3: return R"({"t":"multi",)" + id + ",\"v\":" + numbers(in, 40) + "}";
    case 4: return R"({"t":"adsr",)" + id + ",\"v\":" + numbers(in, 5) + "}";
    case 5: return R"({"t":"color",)" + id + ",\"rgb\":" + numbers(in, 4) + "}";
    case 6: return R"({"t":"rel",)" + id + ",\"i\":" + number(in) + "}";
    case 7: return R"({"t":"reset",)" + id + "}";
    case 8: return R"({"t":"watch",)" + id + "}";
    case 9: return R"({"t":"remove",)" + id + "}";
    case 10: return in.next() % 2 ? R"({"t":"undo"})" : R"({"t":"redo"})";
    case 11: return R"({"t":"copy","ids":[")" + std::to_string(in.next() % 16) + "\",\"" + std::to_string(in.next() % 16) + "\"]}";
    case 12: return R"({"t":"cut","ids":[")" + std::to_string(in.next() % 16) + "\"]}";
    case 13: return R"({"t":"paste","page":")" + std::to_string(in.next() % 16) + "\"}";
    case 14:
        return R"({"t":"layout","items":{")" + std::to_string(in.next() % 16) + "\":{\"x\":" + number(in) + ",\"y\":" + number(in) +
               ",\"w\":" + number(in) + ",\"h\":" + number(in) + "}}}";
    case 15: {
        static const char *const keys[] = {"friction", "tension", "attraction", "wall", "rate", "1.friction", "2.rate", "x"};
        return R"({"t":"physicsWidget",)" + id + ",\"key\":\"" + keys[in.next() % 8] + "\"}";
    }
    case 16:
        return R"({"t":"edit",)" + id + ",\"props\":{\"name\":\"n" + std::to_string(in.next()) + "\",\"min\":" + number(in) +
               ",\"max\":" + number(in) + ",\"step\":" + number(in) + ",\"count\":" + number(in) + ",\"curve\":" + number(in) +
               ",\"physics\":{\"mode\":" + number(in) + ",\"friction\":" + number(in) + ",\"tension\":" + number(in) +
               ",\"attraction\":" + number(in) + "}}}";
    default: return in.text(512);
    }
}

void check(const ListBackend &backend)
{
    std::set<std::uint64_t> ids;
    for (const Control &c : backend.list) {
        if (!c.id || !ids.insert(c.id).second) std::abort();
        for (const double x : c.numbers())
            if (!std::isfinite(x)) std::abort();
        const bool ranged = c.kind == Control::Kind::Slider || c.kind == Control::Kind::Pad;
        if (ranged && (c.value < c.min || c.value > c.max)) std::abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    Reader in{data, size};
    ListBackend backend;
    for (int kind = 0; kind < Control::kKindCount; ++kind) {
        Control c;
        c.kind = Control::Kind(kind);
        c.physics.mode = kind % 2 ? physics::Settings::MassSpring : physics::Settings::Interpolate;
        if (c.kind == Control::Kind::Points) c.count = 3, c.balls.resize(2), c.balls[0].own = true;
        backend.add(c);
    }
    Hub hub(&backend);
    hub.setPage("<html></html>", "default-src 'none'");
    std::vector<ClientId> clients;
    std::map<ClientId, websocket::Bytes> wire;
    std::int64_t now = 0;
    for (int ops = 0; in.more() && ops < 600; ++ops) {
        const int op = in.next();
        const ClientId client = clients.empty() ? 0 : clients[std::size_t(in.next()) % clients.size()];
        switch (op % 10) {
        case 0: {
            const ClientId id = hub.open("10.0.0." + std::to_string(op % 3), now);
            if (!id) break;
            clients.push_back(id);
            const std::string head =
                op < 200 ? "GET /ws HTTP/1.1\r\nHost: 10.0.0.1\r\nUpgrade: websocket\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n"
                         : in.text(1000);
            hub.receive(id, reinterpret_cast<const std::uint8_t *>(head.data()), head.size(), now);
            break;
        }
        case 1: {
            const std::string raw = in.text(1000);
            hub.receive(client, reinterpret_cast<const std::uint8_t *>(raw.data()), raw.size(), now);
            break;
        }
        case 2: hub.closed(client); break;
        case 3: hub.tick(now += op); break;
        case 4: hub.stepPhysics(now += 16); break;
        case 5: hub.setSharedPage(op % 20 == 5); break;
        default: {
            const std::string text = message(in);
            const auto frame =
                websocket::encodeMasked(websocket::Text, reinterpret_cast<const std::uint8_t *>(text.data()), text.size(), 0x01020304);
            hub.receive(client, frame.data(), frame.size(), now);
        }
        }
        check(backend);
        for (Out &out : hub.drain()) {
            auto &bytes = wire[out.client];
            bytes.insert(bytes.end(), out.bytes.begin(), out.bytes.end());
        }
    }
    for (int i = 0; i < 20; ++i) hub.stepPhysics(now += 16);
    check(backend);
    for (auto &[id, bytes] : wire) { // an HTTP head, then nothing but whole frames
        static const std::string end = "\r\n\r\n";
        const auto head = std::search(bytes.begin(), bytes.end(), end.begin(), end.end());
        if (head == bytes.end() || std::string(bytes.begin(), bytes.begin() + 12) != "HTTP/1.1 101") continue;
        bytes.erase(bytes.begin(), head + 4);
        websocket::Frame frame;
        while (!bytes.empty())
            if (websocket::decodeFromServer(bytes, std::uint64_t{1} << 24, frame) != websocket::DecodeStatus::Frame) std::abort();
    }
    for (const Control &c : backend.list) { // what is saved reads back the same
        const std::string saved = c.toJson();
        if (const std::string again = Control::fromJson(saved).toJson(); again != saved) {
            std::fprintf(stderr, "saved  %s\nreread %s\n", saved.c_str(), again.c_str());
            std::abort();
        }
    }
    return 0;
}
