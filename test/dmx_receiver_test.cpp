// DmxReceiver: what each datagram becomes (levels, Sync, timecode, a line, a count), the card it must arrive on, and on the loopback.
#include "check.h"
#include "net/interfaces.h"

#include <pxs/core/net/dmx_receiver.h>
#include <pxs/core/net/dmx_sender.h>

using namespace pxs::core;
using namespace pxs::core::net;

namespace {

const Address kA{0x0A000001, 5568}, kB{0x0A000002, 5568}; // 10.0.0.1, 10.0.0.2
const dmx::Bytes kCidA(16, 'a'), kCidB(16, 'b');

dmx::Frame frame(bool sacn, int universe, std::uint8_t sequence, std::uint8_t first, const dmx::Bytes &cid = kCidA)
{
    dmx::Frame f;
    f.sacn = sacn;
    f.universe = universe;
    f.sequence = sequence;
    if (sacn) f.cid = cid;
    f.values.assign(std::size_t(dmx::kChannelCount), 0);
    f.values[0] = first;
    return f;
}

struct Fixture {
    Loop loop;
    DmxReceiver receiver{loop};
    std::vector<int> told;
    std::vector<std::string> lines, times;
    Fixture()
    {
        receiver.frame = [this](bool, int universe) { told.push_back(universe); };
        receiver.logged = [this](const std::string &line) { lines.push_back(line); };
        receiver.timecode = [this](const timecode::Timecode &t) { times.push_back(t.toString()); };
    }
    bool give(const dmx::Bytes &packet, const Address &from, bool sacn, std::uint32_t card = 0)
    {
        return receiver.ingest(packet.data(), packet.size(), from, sacn, card);
    }
    bool give(const dmx::Frame &f, const Address &from = kA) { return give(dmx::encode(f), from, f.sacn); }
    int level(bool sacn, int universe, bool externalOnly = false) const
    {
        const auto levels = receiver.merged(sacn, universe, dmx::MergeMode::HTP, externalOnly);
        return levels.empty() ? -1 : levels[0];
    }
    bool last(const std::string &end) const
    {
        const std::string &line = lines.back();
        return line.size() >= end.size() && line.compare(line.size() - end.size(), end.size(), end) == 0;
    }
};

void frames()
{
    Fixture f;
    CHECK(f.give(frame(true, 1, 10, 5)) && f.told == std::vector<int>{1} && f.level(true, 1) == 5);
    CHECK(f.lines.back().rfind("RX · sACN · U1 · 10.0.0.1", 0) == 0 && f.lines.back().find(" · 1=5, 2=0") != std::string::npos); // its first: every channel
    CHECK(!f.give(frame(true, 1, 9, 6)) && f.receiver.stats().reordered == 1 && f.level(true, 1) == 5); // late
    CHECK(f.give(frame(true, 1, 11, 5)) && f.last("unchanged"));
    auto end = frame(true, 1, 12, 0);
    end.terminated = true;
    CHECK(!f.give(end) && f.receiver.sources().streams().empty() && f.last("stream terminated"));
    CHECK(!f.give({'n', 'o'}, kA, true) && f.receiver.stats().invalid == 1 && f.lines.back().rfind("RX unsupported", 0) == 0);
    CHECK(f.receiver.stats().datagrams == 5 && f.receiver.stats().received == 2);
    CHECK(f.give(frame(false, 0, 1, 7)) && f.level(false, 0) == 7 && f.lines.back().rfind("RX · Art-Net · U0", 0) == 0);
}

void synchronized()
{
    Fixture f;
    const auto send = [&](int universe, std::uint8_t sequence, std::uint8_t value) {
        auto one = frame(true, universe, sequence, value);
        one.sync = 100;
        return f.give(one);
    };
    const auto sync = [&](std::uint8_t sequence) { return f.give(dmx::encode(dmx::Sync{100, sequence, kCidA}), kA, true); };
    CHECK(send(1, 1, 10) && send(2, 1, 10) && f.told == std::vector<int>({1, 2})); // no Sync packet yet: at once
    f.told.clear();
    CHECK(sync(1) && f.told.empty() && f.last("nothing waited"));
    CHECK(send(1, 2, 20) && send(2, 2, 20) && f.told.empty() && f.level(true, 1) == 10 && f.last("waits for sync U100"));
    CHECK(sync(2) && f.told == std::vector<int>({1, 2}) && f.level(true, 1) == 20 && f.level(true, 2) == 20 && f.last("U1, U2"));
    CHECK(f.receiver.stats().invalid == 0 && f.receiver.stats().received == 6);
}

void artNetTimecode()
{
    Fixture f;
    const timecode::Timecode at{10, 20, 30, 12, timecode::TcRate::Fps25};
    for (const int stream : {0, 4}) CHECK(f.give(timecode::artnet::encode({at, stream}), kA, false));
    CHECK(f.times == std::vector<std::string>{"10:20:30:12"} && f.lines.size() == 2); // the master stream's; a line for each
    CHECK(!f.give(timecode::artnet::encode({at, 0}), kA, true) && f.receiver.stats().invalid == 1); // sACN has none
}

void ours()
{
    Fixture f;
    f.receiver.ownLabel = "Test output";
    f.receiver.own = [](const dmx::Frame &one, const Address &from) { return one.cid == kCidA && from.ip == kA.ip; };
    CHECK(f.give(frame(true, 2, 1, 80)) && f.told.empty()); // not told: it is ours
    CHECK(f.give(frame(true, 2, 1, 30, kCidB), kB) && f.told == std::vector<int>{2});
    CHECK(f.level(true, 2) == 80 && f.level(true, 2, true) == 30);
    int own = 0;
    for (const auto &entry : f.receiver.sources().streams()) own += entry.second.own && entry.second.frame.name == "Test output";
    CHECK(own == 1);
}

// Who is told may destroy the receiver
void destroyed()
{
    Loop loop;
    auto receiver = std::make_unique<DmxReceiver>(loop);
    auto synced = frame(true, 1, 1, 1);
    synced.sync = 9;
    const auto give = [&](const dmx::Bytes &packet) { receiver->ingest(packet.data(), packet.size(), kA, true); };
    give(dmx::encode(synced));
    give(dmx::encode(dmx::Sync{9, 1, kCidA}));
    for (const int universe : {1, 2}) {
        synced.universe = universe;
        synced.sequence = 2;
        give(dmx::encode(synced));
    }
    int told = 0;
    receiver->frame = [&](bool, int) {
        ++told;
        receiver.reset();
    };
    give(dmx::encode(dmx::Sync{9, 2, kCidA}));
    CHECK(told == 1 && !receiver);
}

std::vector<Interface> twoCards(bool) { return {{0x0A000009, 0xFF000000, 3}, {0x02000009, 0xFF000000, 4}}; }

void anotherCard()
{
    const auto real = listInterfaces;
    listInterfaces = twoCards;
    Fixture f;
    std::string error;
    CHECK(!f.receiver.open({"10.0.0.77"}, &error) && error == "The network interface is unavailable" && !f.receiver.open({"no"}));
    CHECK(f.receiver.open({"10.0.0.9", false, false}));
    const auto packet = dmx::encode(frame(false, 0, 1, 7));
    CHECK(f.give(packet, kA, false, 3) && !f.give(packet, kB, false, 4) && f.receiver.stats().otherInterface == 1);
    CHECK(f.give(packet, {0x0A000009, 1}, false, 1) && f.give(packet, {0x7F000001, 1}, false, 1)); // this machine's, by the loopback
    listInterfaces = real;
}

std::uint16_t freePort(Loop &loop)
{
    UdpSocket probe(loop);
    UdpSocket::Options any;
    any.ipv6 = false;
    return probe.open(any) ? probe.local().port : 0;
}

void onTheLoopback()
{
    Fixture f;
    std::string error;
    DmxReceiver::Options options{"127.0.0.1", true, true, 0, 0};
    bool open = false;
    for (int i = 0; i < 20 && !open; ++i) { // ports the system had free: a fixed one may be lent to another program
        options.artNetPort = freePort(f.loop);
        options.sacnPort = freePort(f.loop);
        open = f.receiver.open(options, &error);
    }
    CHECK(open);
    Loop other;
    DmxReceiver second(other);
    CHECK(second.open(options)); // the ports are shared
    second.close();
    CHECK(f.receiver.isOpen() && f.receiver.artNet().ip == 0x7F000001);
    UdpSocket sender(f.loop);
    UdpSocket::Options from;
    from.interfaceAddress = "127.0.0.1";
    CHECK(sender.open(from));
    CHECK(sender.send(dmx::encode(frame(false, 3, 1, 42)), {0x7F000001, options.artNetPort}) && sender.send(dmx::encode(frame(true, 5, 1, 43)), {0x7F000001, options.sacnPort}));
    for (int i = 0; i < 200 && f.told.size() < 2; ++i) f.loop.runOnce(10);
    CHECK(f.level(false, 3) == 42 && f.level(true, 5) == 43 && f.receiver.stats().otherInterface == 0);
    if (f.receiver.listen({5}, &error)) { // a machine without multicast on its loopback refuses
        CHECK(f.receiver.listensTo(5) && f.receiver.listen({6}) && !f.receiver.listensTo(5));
    }
    f.receiver.close();
    CHECK(!f.receiver.isOpen() && !f.receiver.listensTo(6));
}

// The card a datagram came by
void arrival()
{
    Loop loop;
    UdpSocket in(loop), out(loop);
    UdpSocket::Options options;
    options.ipv6 = false;
    options.arrival = true;
    CHECK(in.open(options) && out.open(options));
    std::uint32_t card = 0;
    int got = 0;
    in.received = [&](const std::uint8_t *data, std::size_t size, const Address &from) {
        card = in.arrivedOn();
        got += size == 3 && data[2] == 9 && from.port == out.local().port;
    };
    CHECK(out.send({7, 8, 9}, {0x7F000001, in.local().port}));
    for (int i = 0; i < 200 && !got; ++i) loop.runOnce(10);
    CHECK(got == 1 && card != 0);
    for (const Interface &i : listInterfaces(true))
        if (i.address == 0x7F000001) CHECK(card == i.index);
}

} // namespace

int main()
{
    frames();
    synchronized();
    artNetTimecode();
    ours();
    destroyed();
    anotherCard();
    onTheLoopback();
    arrival();
    return pxs_test::finish("dmx_receiver");
}
