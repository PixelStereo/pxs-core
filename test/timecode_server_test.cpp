// The timecode server (apps/timecode_server), as a client sees it: its time, its settings, its MTC. Its clock is the test's: nothing waits
#include "timecode_server/timecode_server.h"

#include "apps.h"

#include <atomic>
#include <mutex>

using namespace pxs::core;
using namespace pxs_test;
using pxs::apps::Timecode;
using pxs::apps::TimecodeServer;
namespace tc = pxs::core::timecode;

namespace {

struct Time { // read by the MTC thread too
    std::shared_ptr<std::atomic<std::int64_t>> ns = std::make_shared<std::atomic<std::int64_t>>(0);
    void pass(double seconds) { *ns += std::int64_t(std::llround(seconds * 1e9)); }
    tc::TcClock::Now now() const
    {
        return [ns = ns] { return ns->load(); };
    }
};

Timecode::Settings settings(const Time &time, const char *start = "01:00:00:00")
{
    Timecode::Settings s;
    s.now = time.now();
    s.start = *tc::Timecode::parse(start, s.rate);
    return s;
}

void isReadAndDriven()
{
    Time time;
    TimecodeServer server("Timecode", local(), settings(time));
    auto &app = server.app();
    CHECK(app.tree().check().empty());
    CHECK(app.start());
    Client client(app);
    CHECK(client.value("/timecode") == Value("01:00:00:00") && client.value("/timecode/run") == Value(false));

    // It runs when asked, and says each new time to who listens
    client.listen("/timecode");
    client.listen("/timecode/start");
    CHECK(client.write("/timecode/run", {Value(true)}));
    CHECK(client.until([&] { return server.timecode().clock().shown().running; }));
    time.pass(2.4);
    CHECK(client.until([&] { return client.value("/timecode") == Value("01:00:02:10"); }));

    // Stopped, it holds; located, it is at its start
    client.write("/timecode/run", {Value(false)});
    CHECK(client.until([&] { return !server.timecode().clock().shown().running; }));
    time.pass(5);
    CHECK_EQ(server.timecode().text(), "01:00:02:10");
    client.write("/timecode/locate");
    CHECK(client.until([&] { return client.value("/timecode") == Value("01:00:00:00"); }));

    // Another rate: the same moment in its frames, and 29.97 numbers them with drop frame
    client.write("/timecode/rate", {Value("29.97")});
    CHECK(client.until([&] { return client.value("/timecode/start").text().find(';') != std::string::npos; }));
    const auto &tree = app.tree();
    for (const char *wrong : {"not a time", "25:00:00;00", "00:01:00;00"}) // the last one is a frame that drop frame skips
        CHECK(tree.write("/timecode/start", {Value(wrong)}) == tree::WriteResult::Rejected);
    CHECK(tree.write("/timecode/rate", {Value("26")}) == tree::WriteResult::Rejected);
    CHECK(tree.write("/timecode/start", {Value("10:00:00;00")}) == tree::WriteResult::Changed && server.timecode().text() == "10:00:00;00");
}

// What it sends, another one follows: a whole chain, MTC between them
void sendsAndFollowsMtc()
{
    Time time;
    Timecode::Settings follows;
    follows.now = time.now();
    follows.follow = true;
    TimecodeServer slave("Slave", local(), follows);
    CHECK(slave.app().tree().write("/timecode/run", {Value(true)}) == tree::WriteResult::Rejected); // the time is the master's
    CHECK(slave.app().tree().write("/timecode/locate", {}) == tree::WriteResult::Rejected);

    std::mutex mutex;
    std::vector<std::vector<std::uint8_t>> sent;
    auto sends = settings(time, "02:00:00:00");
    sends.run = true;
    sends.mtcSink = [&](std::uint64_t, const std::vector<std::uint8_t> &message) {
        const std::lock_guard<std::mutex> lock(mutex);
        sent.push_back(message);
    };
    TimecodeServer master("Master", local(), sends);
    const auto relay = [&] {
        const std::lock_guard<std::mutex> lock(mutex);
        for (const auto &m : sent) slave.timecode().receive(m.data(), m.size());
        sent.clear();
        const auto gap = master.timecode().clock().shown().frames - slave.timecode().clock().shown().frames;
        return slave.timecode().clock().shown().running && std::fabs(gap) <= 2;
    };
    bool there = false;
    for (int i = 0; i < 2000 && !there; ++i) { // a quarter frame at a time, as the thread sends them
        time.pass(0.01);
        there = master.app().loop().runUntil(relay, 1);
    }
    CHECK(there);
    CHECK_EQ(slave.timecode().text().substr(0, 6), "02:00:");
}

// A console's time, from the network to what a client of the server reads
void followsArtNet()
{
    Time time;
    Timecode::Settings follows;
    follows.now = time.now();
    net::Loop loop;
    net::UdpSocket console(loop);
    CHECK(console.open({}));
    follows.artnetIn = console.local().port; // a port that is free once this one is closed
    console.close();
    TimecodeServer server("Follower", local(), follows);
    std::string error;
    CHECK(server.timecode().openPorts(&error) && server.app().start());
    CHECK(server.app().tree().write("/timecode/run", {Value(true)}) == tree::WriteResult::Rejected);
    CHECK(console.open({}));
    const auto say = [&](const char *at, int stream) {
        CHECK(console.send(tc::artnet::encode({*tc::Timecode::parse(at, tc::TcRate::Fps30), stream}), {0x7F000001, follows.artnetIn}));
    };
    Client client(server.app());
    client.listen("/timecode");
    say("09:09:09:09", 3); // another stream than the master
    say("10:20:30:12", 0);
    CHECK(client.until([&] { return client.value("/timecode") == Value("10:20:30:12"); }));
    CHECK(server.timecode().clock().shown().running);
    time.pass(1); // the console stopped: it holds
    CHECK(!server.timecode().clock().shown().running && !server.timecode().clock().sent());
}

} // namespace

int main()
{
    isReadAndDriven();
    followsArtNet();
    sendsAndFollowsMtc();
    return finish("timecode_server");
}
