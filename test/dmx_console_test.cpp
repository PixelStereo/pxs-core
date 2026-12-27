// The DMX console (apps/dmx_console) from end to end: OSC, OSCQuery and MIDI come in as bytes, Art-Net and sACN are read off a socket.
#include "dmx_console/dmx_console.h"

#include <pxs/core/app/file.h>

#include "apps.h"

#include <algorithm>
#include <thread>
#ifndef _WIN32
#include <sys/resource.h>
#endif

using namespace pxs::core;
using namespace pxs_test;
using pxs::apps::DmxConsole;

namespace {

// A node on the network: what it hears, as a receiver keeps it
class Receiver {
public:
    explicit Receiver(net::Loop &loop) : m_socket(loop)
    {
        m_socket.received = [this](const std::uint8_t *data, std::size_t size, const net::Address &sender) {
            from = sender;
            dmx::Frame frame;
            if (dmx::decode(data, size, data[0] == 0, frame)) heard.push_back(frame);
            else if (size == 638 && data[125] == 0xDD) { // the per-channel priorities, which decode() leaves to who wants them
                frame.sacn = true;
                frame.startCode = 0xDD;
                frame.sequence = data[111];
                frame.universe = data[113] << 8 | data[114];
                frame.values.assign(data + 126, data + size);
                heard.push_back(frame);
            } else CHECK(false);
        };
        CHECK(m_socket.open({.interfaceAddress = "127.0.0.1"}));
    }
    int port() const { return m_socket.local().port; }
    // The last level heard on that channel of that wire universe; -1: none yet
    int level(int universe, int channel) const
    {
        const auto last =
            std::find_if(heard.rbegin(), heard.rend(), [&](const dmx::Frame &f) { return f.universe == universe && !f.startCode; });
        return last == heard.rend() || channel > int(last->values.size()) ? -1 : last->values[std::size_t(channel - 1)];
    }
    std::vector<dmx::Frame> heard;
    net::Address from;

private:
    net::UdpSocket m_socket;
};

dmx::Output outputTo(int port, dmx::Protocol protocol = dmx::Protocol::ArtNet)
{
    dmx::Output output;
    output.name = protocol == dmx::Protocol::Sacn ? "sACN" : "Art-Net";
    output.protocol = protocol;
    output.delivery = dmx::Delivery::Unicast;
    output.destinations = {"127.0.0.1"};
    output.port = port;
    output.rate = 44;
    return output;
}

// Two fixtures on one output: "front" (a dimmer and a color, the first universe from 10), "spot" (pan on 16 bits, no dimmer, the next one from 1)
DmxConsole::Patch patch(int port, dmx::Protocol protocol = dmx::Protocol::ArtNet)
{
    DmxConsole::Patch p;
    const auto output = p.addOutput(outputTo(port, protocol));
    const int first = protocol == dmx::Protocol::Sacn ? 1 : 0;
    p.addFixture("Front", output, first, 10, {"dimmer", "red", "green", "blue"});
    p.addFixture("Spot", output, first + 1, 1, {"pan:16", "lamp"});
    return p;
}

void midi(DmxConsole &console, const midi::Bytes &bytes)
{
    console.app().midi("Desk", bytes.data(), bytes.size());
}

interaction::Stage smooth(double seconds)
{
    auto stage = interaction::Stage::made(filter::Kind::Average);
    stage.a = seconds;
    return stage;
}

// A level said over the network is on the wire, whoever says it
void isPlayedOverTheNetwork()
{
    app::App listener("Receiver", local()); // a loop of its own, only to make its port before the console
    Receiver node(listener.loop());
    DmxConsole console("Console", local(), patch(node.port()));
    auto &app = console.app();
    CHECK(app.tree().check().empty());
    CHECK(app.start());
    const auto until = [&](const std::function<bool()> &done) {
        return app.loop().runUntil(
            [&] {
                listener.loop().runOnce(0);
                return done();
            },
            kPatienceMs);
    };
    CHECK(until([&] { return node.level(0, 10) == 0 && node.level(1, 1) == 0; })); // streamed from the start, both universes

    Remote remote(app); // plain OSC
    remote.send("/front/dimmer", "f", {osc::Value(1.0f)});
    remote.send("/spot/pan", "f", {osc::Value(0.5f)});
    CHECK(until([&] { return node.level(0, 10) == 255 && node.level(1, 1) == 128; }));
    CHECK(near(node.level(1, 1) * 256 + node.level(1, 2), 65535 * 0.5, 1)); // coarse and fine

    Client client(app); // OSCQuery: found, typed, ranged
    CHECK(client.has("/front/red") && client.has("/master") && client.has("/preset/recall"));
    client.write("/front/red", {Value(0.2)});
    CHECK(until([&] { return node.level(0, 11) == 51; }));

    // The master takes the light, not the color; the spot has no dimmer: all of it. The dark is not a level: they come back
    client.write("/master", {Value(0.5)});
    CHECK(until([&] { return node.level(0, 10) == 128 && node.level(0, 11) == 51; }));
    client.write("/blackout", {Value(true)});
    CHECK(until([&] { return node.level(0, 10) == 0; }));
    client.write("/blackout", {Value(false)});
    client.write("/master", {Value(1.0)});
    CHECK(until([&] { return node.level(0, 10) == 255; }));

    // Art-Net's sequence goes round without its 0, which says "not used"
    CHECK(std::none_of(node.heard.begin(), node.heard.end(), [](const dmx::Frame &f) { return f.sequence == 0; }));
    CHECK(console.sender().owns(node.heard.back(), node.from));
    CHECK(console.sender().state(console.patch().outputs[0].id).level == net::DmxSender::State::Level::Ok);
}

// The frames by hand from here on: the filters and the fades see an exact time
void isPlayedFromAController()
{
    DmxConsole console("Console", local(), patch(6454));
    auto &app = console.app();
    const auto level = [&](const char *path) { return app.tree().find(path)->get()[0].number().value_or(-1); };
    const auto onStage = [&](int universe, int channel) {
        return int(console.universes().at({console.patch().outputs[0].id, universe}).at(std::size_t(channel - 1)));
    };

    CHECK(!app.interactions().wantsMidi());
    auto fader = interaction::fromController(7);
    fader.takeover = interaction::Takeover::Jump;
    fader.filters = {interaction::Stage::remap(0, 1, 0, 0.8), smooth(1)};
    CHECK(app.map(fader, "/front/dimmer") != 0);
    CHECK(app.map(fader, "/nothing") == 0);
    CHECK(app.interactions().wantsMidi());

    midi(console, midi::controlChange(1, 7, 0.0));
    app.step(0.1);
    midi(console, midi::controlChange(1, 7, 1.0));
    app.step(0.1);
    const double early = level("/front/dimmer");
    CHECK(early > 0 && early < 0.8);            // on its way: the filter's window is a second
    for (int i = 0; i < 12; ++i) app.step(0.1); // no other message: the filter goes on by itself
    CHECK(near(level("/front/dimmer"), 0.8, 1e-6) && onStage(0, 10) == 204);

    // Another controller, a note, another channel: not it
    midi(console, midi::controlChange(1, 8, 0.1));
    midi(console, midi::noteOn(1, 7, 0.1));
    app.step(1);
    CHECK(near(level("/front/dimmer"), 0.8, 1e-6));

    // An OSC address of a remote's own: a color in one message to three channels, each its own argument
    for (const auto &[argument, path] : {std::pair{0, "/front/red"}, {1, "/front/green"}, {2, "/front/blue"}}) {
        auto channel = interaction::fromOsc("/remote/color", argument);
        channel.takeover = interaction::Takeover::Jump;
        CHECK(app.map(channel, path) != 0);
    }
    CHECK(app.interactions().oscAddressClaimed("/remote/color"));
    for (const auto &event :
         interaction::eventsOf(osc::Message{"/remote/color", "fff", {osc::Value(1.0f), osc::Value(0.4f), osc::Value(0.0f)}}))
        app.interactions().feed(event);
    app.step(0.02);
    CHECK(onStage(0, 11) == 255 && onStage(0, 12) == 102 && onStage(0, 13) == 0);

    // Pick-up: a real fader that is not where the light is waits to pass by it
    CHECK(app.map(interaction::fromController(20), "/spot/lamp") != 0);
    app.tree().write("/spot/lamp", {Value(0.5)});
    midi(console, midi::controlChange(1, 20, 0.1));
    app.step(0.02);
    CHECK(near(level("/spot/lamp"), 0.5));
    midi(console, midi::controlChange(1, 20, 0.9));
    app.step(0.02);
    CHECK(near(level("/spot/lamp"), 0.9, 0.01));

    // A pad recalls a look; a hand on a fader takes its channel out of the fade, and only that one
    CHECK(app.tree().write("/preset/store", {Value("bright")}) == tree::WriteResult::Changed);
    for (const auto &path : console.levels()) app.tree().write(path, {Value(0.0)});
    interaction::Interaction pad = interaction::Interaction::made(interaction::Source::Midi);
    pad.midiMessage = interaction::MidiKind::Note;
    pad.midiNumber = 36;
    pad.mode = interaction::Mode::Action;
    pad.conditions = {{interaction::ConditionOp::Greater, 0.5, 1}};
    interaction::Consequence bright;
    bright.path = "/front/dimmer";
    bright.value = 0.3;
    pad.onTrue = {bright};
    CHECK(app.interactions().addInteraction(pad) != 0);
    app.tree().write("/preset/fade", {Value(1.0)});
    CHECK(app.tree().write("/preset/recall", {Value("bright")}) == tree::WriteResult::Changed);
    CHECK(app.tree().write("/preset/recall", {Value("nothing")}) == tree::WriteResult::Rejected);
    app.step(0.5);
    midi(console, midi::noteOn(1, 36, 1.0));
    app.step(0.01);
    CHECK(near(level("/front/dimmer"), 0.3));
    app.step(1);
    CHECK(near(level("/front/dimmer"), 0.3) && near(level("/front/red"), 1));
}

// A real run: a value from a port's thread wakes the frames, which rest again once nothing moves
void restsWhenNothingMoves()
{
    DmxConsole console("Console", local(), {});
    auto &app = console.app();
    auto &fade = app.number("/x", 0, 0, 1);
    auto source = interaction::fromController(1);
    source.takeover = interaction::Takeover::Jump;
    CHECK(app.map(source, "/x") != 0);
    CHECK(app.loop().runUntil([&] { return app.nextDueMs() < 0; }, kPatienceMs)); // an edit is looked at, then nothing is due
    std::thread([&] { midi(console, midi::controlChange(1, 1, 1.0)); }).join();
    CHECK(app.loop().runUntil([&] { return near(fade, 1); }, kPatienceMs));
    CHECK(app.loop().runUntil([&] { return app.nextDueMs() < 0; }, kPatienceMs));
}

void keepsItsProject()
{
    DmxConsole console("Console", local(), patch(6454, dmx::Protocol::Sacn));
    auto fader = interaction::fromController(7, 3);
    fader.filters = {smooth(0.2)};
    console.app().map(fader, "/front/dimmer");
    console.app().tree().write("/front/dimmer", {Value(0.6)});
    console.app().tree().write("/preset/store", {Value("one")});
    console.app().tree().write("/master", {Value(0.5)});
    const std::string project = console.toJson();

    std::string error;
    const auto again = DmxConsole::fromJson(project, "Again", local(), &error);
    CHECK(again != nullptr && error.empty());
    if (!again) return;
    CHECK(again->toJson() == project && again->universes() == console.universes());
    CHECK(again->patch().outputs == console.patch().outputs);
    CHECK(again->app().presets() == std::vector<std::string>{"one"});
    const auto &kept = again->app().interactions().interactions();
    CHECK(kept.size() == 1 && kept[0].midiChannel == 3 && kept[0].filters == fader.filters);
    CHECK(!again->app().load(R"({"version":2,"state":{},"interactions":[1]})")); // refused whole: the mapping is still there
    CHECK(again->app().interactions().interactions().size() == 1);

    for (const char *wrong : {"", "[]", R"({"version":1})", R"({"version":1,"patch":{},"app":{},"outputs":[{}]})"})
        CHECK(DmxConsole::fromJson(wrong, "No", local(), &error) == nullptr && !error.empty());
}

// Patched on Art-Net's universe 0, then the output made an sACN one: the project opens, and says which fixture is in the dark
void saysWhatIsInTheDark()
{
    DmxConsole::Patch made;
    const auto output = made.addOutput(outputTo(6454));
    made.addFixture("spot", output, 0, 1, {"dimmer"});
    const auto id = made.addFixture("wash", output, 1, 1, {"dimmer"});
    CHECK(made.problem(*made.registry.findDevice(id)).empty());
    made.outputs[0].protocol = dmx::Protocol::Sacn;
    const DmxConsole console("Console", local(), std::move(made));
    std::string error;
    const auto again = DmxConsole::fromJson(console.toJson(), "Again", local(), &error);
    CHECK(again != nullptr);
    if (!again) return;
    CHECK(again->problems() == std::vector<std::string>{"spot: sACN has universes 1 to 63999, not 0"});
    std::string failed;
    again->sendingFailed = [&failed](const std::string &, const std::string &why) { failed = why; };
    again->app().tree().write("/spot/dimmer", {Value(1.0)});
    CHECK(again->app().loop().runUntil([&failed] { return !failed.empty(); }, kPatienceMs));
}

// A small file of '[' under a key that is copied: refused, where it ended the process
void refusesWhatIsTooDeep()
{
    const std::string deep = std::string(200000, '[') + std::string(200000, ']');
    std::string error;
    CHECK(DmxConsole::fromJson(R"({"version":1,"outputs":[],"app":{},"patch":)" + deep + "}", "No", local(), &error) == nullptr);
    CHECK(!error.empty());
    CHECK(app::nestedWithin(R"({"a":[[1]],"b":"[[[[\"[[[[","c":"\\"})", 3) && !app::nestedWithin("[[[[]]]]", 3));
    CHECK(app::nestedWithin("[[]][[]]]]]][[]]", 2) && app::nestedWithin("", 0));
}

// sACN: the source a receiver knows by its name and priority, its per-channel priorities, and its end, said
void streamsSacn()
{
    net::Loop loop;
    Receiver node(loop);
    net::DmxSender sender(loop);
    auto output = outputTo(node.port(), dmx::Protocol::Sacn);
    output.id = 1;
    output.rate = 100;
    output.priority = 120;
    output.sourceName = "Desk";
    sender.setOutputs({output});
    dmx::Bytes ours(512, 0);
    ours[0] = 1;
    sender.submit({{{1, 7}, {200, 10}}, {{1, 8}, {1}}, {{2, 7}, {99}}}, {{{1, 7}, ours}}); // output 2 is not there
    const auto last = [&](int startCode, int universe) {
        const auto it = std::find_if(node.heard.rbegin(), node.heard.rend(),
                                     [&](const auto &f) { return f.startCode == startCode && f.universe == universe; });
        return it == node.heard.rend() ? nullptr : &*it;
    };
    CHECK(loop.runUntil([&] { return last(0, 7) && last(0, 8) && last(0xDD, 7); }, kPatienceMs));
    if (last(0, 7))
        CHECK(last(0, 7)->name == "Desk" && last(0, 7)->priority == 120 && last(0, 7)->values[0] == 200 && node.level(7, 2) == 10);
    if (last(0xDD, 7)) CHECK(last(0xDD, 7)->values[0] == 120 && last(0xDD, 7)->values[1] == 0);

    // Levels and priorities of a universe are one sequence, without a gap
    int before = -1;
    for (const auto &f : node.heard) {
        if (f.universe != 7) continue;
        CHECK(before < 0 || f.sequence == (before + 1) % 256);
        before = f.sequence;
    }
    // A universe that is no longer given ends, said three times; the other goes on. So does a stop
    const auto ended = [&](int universe) {
        return std::count_if(node.heard.begin(), node.heard.end(), [&](const auto &f) { return f.terminated && f.universe == universe; });
    };
    sender.submit({{{1, 7}, {200}}});
    CHECK(loop.runUntil([&] { return ended(8) == 3; }, kPatienceMs) && ended(7) == 0);
    sender.setOutputs({output}); // the same: not disturbed
    CHECK(ended(7) == 0);
    sender.stop();
    CHECK(loop.runUntil([&] { return ended(7) == 3; }, kPatienceMs));
    CHECK(sender.state(1).level == net::DmxSender::State::Level::Off);

    output.interfaceAddress = "203.0.113.1"; // a card this machine does not have
    sender.setOutputs({output});
    CHECK(sender.state(1).level == net::DmxSender::State::Level::Error && !sender.state(1).error.empty());
}

// Its rate, whatever is submitted; a partial frame is only as long as what was given (an even number, as Art-Net wants)
void keepsItsRate()
{
    net::Loop loop;
    Receiver node(loop);
    net::DmxSender sender(loop);
    auto output = outputTo(node.port());
    output.id = 1;
    output.rate = 20;
    sender.setOutputs({output});
    sender.submit({{{1, 0}, {200}}, {{1, 1}, {200}}});
    loop.runUntil([] { return false; }, 600);
    CHECK(node.heard.size() >= 8 && node.heard.size() <= 30); // about 20 a second and a universe
    CHECK(sender.state(1).packets >= node.heard.size());
    CHECK(!node.heard.empty() && node.heard.back().length == 512);
    output.transmission = dmx::Transmission::Partial;
    sender.setOutputs({output});
    node.heard.clear();
    sender.submit({{{1, 0}, dmx::Bytes(11, 5)}});
    CHECK(loop.runUntil([&] { return !node.heard.empty() && node.heard.back().length == 12; }, kPatienceMs));

    // A universe the protocol has not is said, and the others go on
    sender.submit({{{1, 0}, {7}}, {{1, 40000}, {7}}});
    CHECK(loop.runUntil([&] { return node.level(0, 1) == 7 && !sender.state(1).error.empty(); }, kPatienceMs));
}

// Every channel of a universe is ours: its priority says it, there are no others to send
void sendsNoPrioritiesWhenAllIsOurs()
{
    net::Loop loop;
    Receiver node(loop);
    net::DmxSender sender(loop);
    auto output = outputTo(node.port(), dmx::Protocol::Sacn);
    output.id = 1;
    sender.submit({{{1, 7}, {200}}}, {{{1, 7}, dmx::Bytes(512, 1)}});
    sender.setOutputs({output});
    CHECK(loop.runUntil([&] { return node.heard.size() > 5; }, kPatienceMs));
    CHECK(std::none_of(node.heard.begin(), node.heard.end(), [](const auto &f) { return f.startCode != 0; }));
}

// The same outputs from a thread of their own, called from here
void streamsOnItsThread()
{
    net::Loop loop;
    Receiver node(loop);
    net::DmxThread sender;
    using Level = net::DmxSender::State::Level;
    auto output = outputTo(node.port(), dmx::Protocol::Sacn);
    output.id = 1;
    output.rate = 100;
    sender.submit({{{1, 7}, {200}}}); // before there is an output: kept
    CHECK(sender.state(1).level == Level::Off);
    sender.setOutputs({output});
    CHECK(loop.runUntil([&] { return node.level(7, 1) == 200; }, kPatienceMs));
    CHECK(loop.runUntil([&] { return sender.state(1).level == Level::Ok && sender.state(1).packets > 0; }, kPatienceMs));
    CHECK(sender.owns(node.heard.back(), node.from));
    sender.submit({{{1, 7}, {10}}});
    CHECK(loop.runUntil([&] { return node.level(7, 1) == 10; }, kPatienceMs));

    // An identity given while it runs is the one that goes out
    net::DmxSender::Cid cid{};
    cid.fill(9);
    sender.setCid(cid);
    CHECK(sender.cid() == cid);
    CHECK(loop.runUntil([&] { return std::equal(cid.begin(), cid.end(), node.heard.back().cid.begin(), node.heard.back().cid.end()); }, kPatienceMs));
    CHECK(sender.owns(node.heard.back(), node.from));

    // Stopped: the stream is ended. It starts again, with nothing of before
    sender.stop();
    CHECK(sender.state(1).level == Level::Off);
    CHECK(loop.runUntil([&] { return node.heard.back().terminated; }, kPatienceMs));
    output.protocol = dmx::Protocol::ArtNet;
    output.rate = 44;
    node.heard.clear();
    sender.setOutputs({output});
    sender.submit({{{1, 0}, {77}}});
    CHECK(loop.runUntil([&] { return node.level(0, 1) == 77; }, kPatienceMs));
    CHECK(loop.runUntil([&] { return sender.owns(node.heard.back(), node.from); }, kPatienceMs)); // Art-Net: by where it came from
    auto elsewhere = node.from;
    ++elsewhere.port;
    CHECK(!sender.owns(node.heard.back(), elsewhere));
}

#ifndef _WIN32
// An output that cannot be opened (no descriptor is left here; in a show, its network card is not there yet) starts once it can be
void opensAgain()
{
    net::Loop loop;
    Receiver node(loop);
    net::DmxSender sender(loop);
    auto output = outputTo(node.port());
    output.id = 1;
    rlimit usual{};
    CHECK(getrlimit(RLIMIT_NOFILE, &usual) == 0);
    rlimit none = usual;
    none.rlim_cur = 3; // enough for the loop to wait
    CHECK(setrlimit(RLIMIT_NOFILE, &none) == 0);
    sender.submit({{{1, 0}, {50}}});
    sender.setOutputs({output});
    CHECK(sender.state(1).level == net::DmxSender::State::Level::Error && !sender.state(1).error.empty());
    CHECK(setrlimit(RLIMIT_NOFILE, &usual) == 0);
    CHECK(loop.runUntil([&] { return node.level(0, 1) == 50; }, kPatienceMs));
    CHECK(sender.state(1).level == net::DmxSender::State::Level::Ok);
}
#endif

void checksItsOutputs()
{
    using dmx::Output;
    Output output = outputTo(0);
    CHECK(output.validate().empty() && output.wireUniverse(0) == 0 && output.effectivePort() == dmx::kArtNetPort);
    CHECK(output.wireUniverse(32767) == 32767 && !output.wireUniverse(-1) && !output.wireUniverse(32768));
    output.rate = 45;
    CHECK(!output.validate().empty()); // too fast for Art-Net, not for sACN
    output.protocol = dmx::Protocol::Sacn;
    CHECK(output.validate().empty() && output.wireUniverse(1) == 1 && output.wireUniverse(63999) == 63999 && !output.wireUniverse(64000));
    CHECK(!output.wireUniverse(0));
    for (const char *wrong : {"", "1.2.3", "1.2.3.4.5", "256.1.1.1", "1.2.3.04", "1..2.3", "a.b.c.d", "1.2.3.4 "}) {
        output.destinations = {wrong};
        CHECK(!output.validate().empty());
    }
    output.destinations = {"10.0.0.1", "10.0.0.2"};
    output.id = 0xFFFFFFFFFFFFFFFFu;
    output.transmission = dmx::Transmission::Partial;
    CHECK(dmx::outputFromJson(dmx::toJson(output)) == output);
    const auto held = dmx::outputFromJson(R"({"id":7,"port":1e9,"rate":-4,"priority":"high","protocol":3})");
    CHECK(held && held->id == 0 && held->port == 65535 && held->rate == 1 && held->priority == 100 && !held->sacn());
    CHECK(!dmx::outputFromJson("[]") && !dmx::outputFromJson("{"));
}

} // namespace

int main()
{
    checksItsOutputs();
    isPlayedOverTheNetwork();
    isPlayedFromAController();
    restsWhenNothingMoves();
    keepsItsProject();
    saysWhatIsInTheDark();
    refusesWhatIsTooDeep();
    streamsSacn();
    keepsItsRate();
    sendsNoPrioritiesWhenAllIsOurs();
    streamsOnItsThread();
#ifndef _WIN32
    opensAgain();
#endif
    return finish("dmx_console");
}
