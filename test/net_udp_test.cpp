// UdpSocket and Address, IPv4 and IPv6, on this machine alone.
#include "check.h"

#include <pxs/core/net/server.h>
#include <pxs/core/net/udp.h>
#include <pxs/core/osc/codec.h>

#include <optional>
#include <utility>

using namespace pxs::core::net;

namespace {

Address address(const std::string &text, std::uint16_t port = 0)
{
    Address a;
    CHECK(Address::parse(text, port, a));
    return a;
}

void addresses()
{
    CHECK_EQ(address("192.168.1.20", 6454).text(), "192.168.1.20:6454");
    CHECK_EQ(address("2001:DB8:0::1", 9000).text(), "[2001:db8::1]:9000");
    CHECK(address("[::1]", 9) == address("::1", 9));
    CHECK(address("::ffff:192.168.1.20", 1) == address("192.168.1.20", 1));
    CHECK(!(address("::1") == address("0.0.0.0")) && !(address("::1") == address("::2")));
    // A link-local address says its card: read back, it is the same
    const Address link = address("fe80::1%1", 5);
    CHECK(link.v6 && link.v6->scope == 1);
    const std::string text = link.text();
    CHECK(address(text.substr(0, text.rfind(':')), 5) == link);
    Address untouched{1, 2};
    for (const char *wrong : {"", "localhost", "1.2.3", "1.2.3.4.5", "[1.2.3.4]", ":", "::g", "[::1", "example.com:80"})
        CHECK(!Address::parse(wrong, 7, untouched));
    CHECK((untouched == Address{1, 2}));
}

struct Peer {
    explicit Peer(Loop &loop) : socket(loop)
    {
        socket.received = [this](const std::uint8_t *data, std::size_t size, const Address &sender) {
            heard.assign(data, data + size);
            from = sender;
        };
    }
    std::vector<std::uint8_t> heard;
    std::optional<Address> from;
    UdpSocket socket;
};

bool reaches(Loop &loop, Peer &a, Peer &b, const std::string &host)
{
    b.from.reset();
    std::string error;
    if (!a.socket.send({1, 2, 3}, address(host, b.socket.local().port), &error)) {
        std::fprintf(stderr, "%s: %s\n", host.c_str(), error.c_str());
        return false;
    }
    return loop.runUntil([&] { return b.from.has_value(); }, 2000) && b.heard == std::vector<std::uint8_t>{1, 2, 3} &&
           *b.from == address(host, a.socket.local().port); // the same port in both families
}

void bothFamilies(Loop &loop)
{
    Peer a(loop), b(loop);
    CHECK(a.socket.open({}) && b.socket.open({}));
    CHECK(reaches(loop, a, b, "127.0.0.1") && reaches(loop, a, b, "::1") && reaches(loop, b, a, "::1"));
    // What answers in IPv6 closes the socket it is told on
    b.socket.received = [&b](const std::uint8_t *, std::size_t, const Address &) {
        b.from = Address{};
        b.socket.close();
    };
    b.from.reset();
    CHECK(a.socket.send({1}, address("::1", b.socket.local().port)) && a.socket.send({1}, address("::1", b.socket.local().port)));
    CHECK(loop.runUntil([&] { return b.from.has_value(); }, 2000) && !b.socket.isOpen());
}

void oneFamily(Loop &loop)
{
    Peer four(loop), six(loop);
    std::string error;
    CHECK(four.socket.open({.ipv6 = false}));
    CHECK(!four.socket.send({1}, address("::1", 9), &error) && error == "This socket has no IPv6");
    CHECK(six.socket.open({.interfaceAddress = "::1"}) && six.socket.local().v6);
    CHECK(!six.socket.send({1}, address("127.0.0.1", 9), &error) && error == "This socket has no IPv4");
    CHECK(!four.socket.open({.interfaceAddress = "::1", .ipv6 = false}, &error) && error == "Not an IPv4 address: ::1");
    CHECK(!four.socket.open({.interfaceAddress = "nowhere"}, &error) && !four.socket.isOpen());

    // A port another program has in IPv6 is not ours in IPv4 alone
    CHECK(six.socket.open({.interfaceAddress = "::"}));
    const auto taken = six.socket.local().port;
    CHECK(!four.socket.open({.port = taken}, &error) && !error.empty() && !four.socket.isOpen());
    CHECK(four.socket.open({.port = taken, .ipv6 = false}));
}

void groups(Loop &loop)
{
    Peer a(loop);
    CHECK(a.socket.open({}));
    CHECK(a.socket.join("239.255.0.1") && a.socket.leave("239.255.0.1") && !a.socket.leave("239.255.0.1"));
    CHECK(a.socket.join("ff02::1234%1") && a.socket.leave("ff02::1234%1") && !a.socket.leave("ff02::1234%1"));
    std::string error;
    CHECK(!a.socket.join("127.0.0.1", &error) && !a.socket.join("::1") && !a.socket.join("group") && !error.empty());
}

// An application hears OSC over IPv6, and says the change back to who wrote it
void service(Loop &loop)
{
    pxs::core::tree::Tree tree;
    float level = 0;
    auto &node = tree.add("/level");
    node.type = "f";
    node.access = 3;
    node.get = [&level] { return pxs::core::ValueList{pxs::core::Value(level)}; };
    node.set = [&level](const pxs::core::ValueList &v) {
        level = float(v[0].number().value_or(0));
        return true;
    };
    OscService app(loop, tree, "IPv6");
    ServiceOptions options;
    options.announce = false;
    CHECK(app.start(options));
    CHECK(app.addTarget("::1", 9) && !app.addTarget("localhost", 9));
    app.clearTargets();
    Peer remote(loop);
    CHECK(remote.socket.open({}));
    const auto packet = pxs::core::osc::encode(pxs::core::osc::Message{"/level", "f", {pxs::core::osc::Value(0.5f)}});
    CHECK(remote.socket.send(packet, address("::1", app.oscPort())));
    CHECK(loop.runUntil([&] { return level == 0.5f; }, 2000));
    tree.changed("/level");
    CHECK(loop.runUntil([&] { return remote.from.has_value(); }, 2000));
    CHECK(remote.from && *remote.from == address("::1", app.oscPort()) && remote.heard == packet);
}

} // namespace

int main()
{
    addresses();
    Loop loop;
    if (UdpSocket probe(loop); !probe.open({.interfaceAddress = "::1"})) {
        std::puts("net_udp: no IPv6 on this machine, its sockets are not tested");
        CHECK(probe.open({}) && !probe.local().v6);
        return pxs_test::finish("net_udp");
    }
    bothFamilies(loop);
    oneFamily(loop);
    groups(loop);
    service(loop);
    return pxs_test::finish("net_udp");
}
