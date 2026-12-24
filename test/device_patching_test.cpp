// Patching and routing: endpoints made and let go for the connections of a device, and where a value goes. Over a RegistryStore: what the
// platform's registry does besides (its sockets) is not here.
#include "check.h"

#include <pxs/core/device/patching.h>
#include <pxs/core/device/routing.h>
#include <pxs/core/device/store.h>

using namespace pxs::core;
using namespace pxs::core::device;
namespace pt = pxs::core::device::patching;

namespace {

// A device made by hand: put into the registry, its id
std::uint64_t put(Registry &registry, Kind kind, const std::string &name)
{
    auto d = defaultDevice(kind);
    d->name = name;
    d->patches.clear();
    return registry.put(*d);
}

std::size_t endpointCount(const Directory &d) { return d.endpoints().size(); }

void store()
{
    Registry registry;
    RegistryStore store(registry);
    const auto osc = store.addEndpoint(pt::osc("127.0.0.1", 9001));
    CHECK(osc != 0);
    CHECK(store.addEndpoint(pt::osc(" 127.0.0.1 ", 9001)) == osc); // the same point of the transport
    CHECK(store.addEndpoint(pt::osc("", 9001)) == 0);              // not valid
    Endpoint server;
    server.kind = Kind::OscQuery;
    server.host = "127.0.0.1";
    server.port = 5000;
    CHECK(store.addEndpoint(server) == 0); // found, not made

    const auto device = put(registry, Kind::Osc, "Lights");
    Device d = *store.device(device);
    d.patches = {Patch{osc, Direction::Out, 1, 1, 1}};
    CHECK(store.setDevice(d));
    d.patches = {Patch{osc, Direction::Out, 1, 1, 1}, Patch{osc, Direction::In, 1, 1, 1}};
    CHECK(store.setDevice(d));
    Device wrong = d;
    wrong.kind = Kind::Midi;
    CHECK(!store.setDevice(wrong)); // its kind stays

    store.removeEndpoint(osc);
    CHECK(!store.endpoint(osc));
    CHECK(store.device(device)->patches.empty()); // it loses the patch
    store.removeDevice(device);
    CHECK(!store.device(device));
}

void connecting()
{
    Registry registry;
    RegistryStore store(registry);
    const auto lights = put(registry, Kind::Osc, "Lights");
    const auto sound = put(registry, Kind::Osc, "Sound");

    CHECK(pt::connect(store, lights, pt::osc("10.0.0.2", 9001), Direction::Out));
    CHECK(endpointCount(store) == 1);
    const auto first = pt::find(store, pt::osc("10.0.0.2", 9001));
    CHECK(first != 0);
    CHECK(store.device(lights)->patches.size() == 1);
    CHECK(pt::connect(store, lights, pt::osc("10.0.0.2", 9001), Direction::Out)); // again: nothing more
    CHECK(store.device(lights)->patches.size() == 1);
    CHECK(pt::connect(store, sound, pt::osc("10.0.0.2", 9001), Direction::Out));
    CHECK(endpointCount(store) == 1); // shared
    CHECK(pt::users(store, first).size() == 2);

    // A refused connection leaves nothing behind: an OSC device on a MIDI port
    CHECK(!pt::connect(store, lights, pt::midi("Port A"), Direction::Out));
    CHECK(endpointCount(store) == 1);
    CHECK(!pt::connect(store, 999, pt::osc("10.0.0.3", 9001), Direction::Out)); // no such device
    CHECK(endpointCount(store) == 1);

    // Moving one device never moves the other
    const Patch from = store.device(lights)->patches.front();
    CHECK(pt::relink(store, lights, from, pt::osc("10.0.0.9", 9002)));
    CHECK(endpointCount(store) == 2);
    CHECK(store.device(sound)->patches.front().endpoint == first);
    CHECK(store.endpoint(store.device(lights)->patches.front().endpoint)->host == "10.0.0.9");
    CHECK(!pt::relink(store, lights, from, pt::osc("10.0.0.5", 9001))); // that patch is no longer there

    // What it left stays while the other is on it, goes when nobody is
    CHECK(store.endpoint(first));
    CHECK(pt::disconnect(store, sound, store.device(sound)->patches.front()));
    CHECK(!store.endpoint(first));
    CHECK(!pt::disconnect(store, sound, from));

    pt::removeDevice(store, lights);
    CHECK(endpointCount(store) == 0);
}

void movingAll()
{
    Registry registry;
    RegistryStore store(registry);
    const auto a = put(registry, Kind::Osc, "A");
    const auto b = put(registry, Kind::Osc, "B");
    const auto c = put(registry, Kind::Osc, "C");
    for (const auto id : {a, b, c}) CHECK(pt::connect(store, id, pt::osc("10.0.0.1", 9001), Direction::Out));
    CHECK(pt::connect(store, a, pt::osc("10.0.0.1", 9001), Direction::In));
    const auto from = pt::find(store, pt::osc("10.0.0.1", 9001));
    const auto to = pt::obtain(store, pt::osc("10.0.0.2", 9001));
    CHECK(to != 0 && to != from);

    pt::moveAll(store, from, to, Direction::In); // only the inputs
    CHECK(store.endpoint(from));
    CHECK(store.device(a)->patches.size() == 2);
    pt::moveAll(store, from, to, std::nullopt, c); // all but C
    CHECK(store.endpoint(from)); // C is still on it
    CHECK(pt::users(store, from).size() == 1 && pt::users(store, from).front()->id == c);
    pt::moveAll(store, from, to);
    CHECK(!store.endpoint(from)); // nobody left
    CHECK(pt::users(store, to).size() == 3);
    pt::moveAll(store, to, to); // onto itself: nothing
    CHECK(store.endpoint(to));
}

void audio()
{
    Registry registry;
    RegistryStore store(registry);
    const auto clock = put(registry, Kind::Timecode, "Clock");
    CHECK(pt::connect(store, clock, pt::audio("Built-in"), Direction::Out, 2));
    const auto id = pt::find(store, pt::audio("Built-in"));
    CHECK(id != 0 && store.device(clock)->patches.front().channel == 2);
    CHECK(pt::retargetAudio(store, 12345, "x") == 0);
    CHECK(pt::retargetAudio(store, id, "Built-in") == id);

    // Another device of the machine: the same endpoint, its name follows because nobody typed it
    CHECK(pt::retargetAudio(store, id, "USB") == id);
    CHECK(store.endpoint(id)->audioDevice == "USB" && store.endpoint(id)->name == "USB");
    CHECK(store.device(clock)->patches.front().endpoint == id);

    // One that has its own endpoint already takes the connections
    const auto other = pt::obtain(store, pt::audio("HDMI"));
    CHECK(other != 0 && other != id);
    CHECK(pt::retargetAudio(store, id, "HDMI") == other);
    CHECK(!store.endpoint(id));
    CHECK(store.device(clock)->patches.front().endpoint == other);

    // An audio endpoint stays when nothing is connected to it
    CHECK(pt::disconnect(store, clock, store.device(clock)->patches.front()));
    CHECK(store.endpoint(other));
}

void freePorts()
{
    Registry registry;
    RegistryStore store(registry);
    CHECK(pt::freeOscPort(store, Direction::Out) == 9001 && pt::freeOscPort(store, Direction::In) == 8001);
    store.addEndpoint(pt::osc("127.0.0.1", 9001));
    store.addEndpoint(pt::osc("127.0.0.1", 9002));
    store.addEndpoint(pt::oscListen(8001));
    CHECK(pt::freeOscPort(store, Direction::Out) == 9003);
    CHECK(pt::freeOscPort(store, Direction::In) == 8002);

    CHECK(pt::freeMidiPort(store, {}).empty());
    CHECK(pt::freeMidiPort(store, {"A", "B"}) == "A");
    store.addEndpoint(pt::midi("A"));
    CHECK(pt::freeMidiPort(store, {"A", "B"}) == "B");
    store.addEndpoint(pt::midi("B"));
    CHECK(pt::freeMidiPort(store, {"A", "B"}) == "A"); // all used: the first
    CHECK(pt::virtualMidi("Synop Midi").isVirtual());
}

void routing()
{
    Registry registry;
    RegistryStore store(registry);
    Mute mute;
    CHECK(route(store, mute, 99).refusal == Refusal::Gone);

    const auto device = put(registry, Kind::Midi, "Keys");
    CHECK(route(store, mute, device).refusal == Refusal::SendsToNothing);
    CHECK(pt::connect(store, device, pt::midi("A"), Direction::Out));
    CHECK(pt::connect(store, device, pt::midi("B"), Direction::Out));
    CHECK(pt::connect(store, device, pt::midi("C"), Direction::In));
    auto plan = route(store, mute, device);
    CHECK(plan.ok() && plan.targets.size() == 2); // every output, in patch order
    CHECK(plan.targets[0].endpoint.midiPort == "A" && plan.targets[1].endpoint.midiPort == "B");
    plan = route(store, mute, device, Direction::In);
    CHECK(plan.ok() && plan.targets.size() == 1 && plan.targets[0].endpoint.midiPort == "C");

    CHECK(mute.set(Kind::Midi, true) && !mute.set(Kind::Midi, true));
    CHECK(route(store, mute, device).refusal == Refusal::Muted);
    CHECK(mute.set(Kind::Midi, false) && !mute.set(Kind::Midi, false));
    CHECK(route(store, mute, device).ok());

    // A timecode device: muting the kind of an endpoint silences that endpoint only
    const auto clock = put(registry, Kind::Timecode, "Clock");
    CHECK(pt::connect(store, clock, pt::midi("A"), Direction::Out));
    CHECK(pt::connect(store, clock, pt::audio("USB"), Direction::Out));
    CHECK(route(store, mute, clock).targets.size() == 2);
    mute.set(Kind::Audio, true);
    plan = route(store, mute, clock);
    CHECK(plan.ok() && plan.targets.size() == 1 && plan.targets[0].endpoint.kind == Kind::Midi);
    mute.set(Kind::Midi, true);
    CHECK(route(store, mute, clock).refusal == Refusal::Muted); // all that was left is muted
    mute.set(Kind::Timecode, true);
    CHECK(mute.kinds().size() == 3);

    // The plan holds copies: an endpoint that goes meanwhile does not take the plan with it
    Mute none;
    plan = route(store, none, device);
    pt::removeDevice(store, device);
    CHECK(plan.targets.size() == 2 && plan.targets[0].endpoint.midiPort == "A");
}

void notes()
{
    SoundingNotes notes;
    CHECK(notes.empty());
    notes.sent("A", {0x90, 60, 100});
    notes.sent("A", {0x91, 64, 100});
    notes.sent("B", {0x90, 60, 100});
    notes.sent("A", {0xB0, 7, 100}); // not a note
    notes.sent("A", {0x90, 60});     // not a message
    notes.sent("A", {0x80, 60, 0});  // ended
    auto off = notes.release("A");
    CHECK(off.size() == 1 && off[0].port == "A" && off[0].bytes == midi::Bytes({0x81, 64, 0}));
    CHECK(notes.release("A").empty()); // forgotten
    notes.sent("B", {0x90, 60, 0});    // a note on of velocity 0 ends it
    CHECK(notes.empty());

    notes.sent("A", {0x92, 40, 1});
    notes.sent("B", {0x93, 41, 1});
    notes.forget("B");
    off = notes.releaseAll();
    CHECK(off.size() == 1 && off[0].bytes == midi::Bytes({0x82, 40, 0}));
    CHECK(notes.empty() && notes.releaseAll().empty());
}

} // namespace

// A port out of 1 to 65535 is none, not another port it wraps to
void portsOutOfRange()
{
    CHECK_EQ(pt::osc("10.0.0.1", 9000).port, std::uint16_t(9000));
    CHECK(pt::osc("10.0.0.1", 9000).validate().empty());
    for (const int port : {0, -1, 65536, 70000, 1 << 20}) {
        const Endpoint e = pt::osc("10.0.0.1", port);
        CHECK_EQ(e.port, std::uint16_t(0));
        CHECK(!e.validate().empty());
    }
}

// What the network announces is known by its name: found again elsewhere it keeps its ids, and one made by hand is another
void announcedDevices()
{
    Registry registry;
    Endpoint server;
    server.kind = Kind::OscQuery;
    server.name = "Desk";
    server.host = "10.0.0.9";
    server.port = 80;
    const auto manual = registry.put(server);
    const auto first = pt::announced(registry, "Desk", "10.0.0.1", 5000);
    CHECK(first.added && !first.moved && first.endpoint != manual);
    CHECK(registry.devices().size() == 1 && !registry.devices()[0]->manual && registry.devices()[0]->patches[0].endpoint == first.endpoint);
    const auto again = pt::announced(registry, "Desk", "10.0.0.1", 5000);
    CHECK(!again.added && !again.moved && again.endpoint == first.endpoint);
    const auto elsewhere = pt::announced(registry, "Desk", "10.0.0.2", 5000);
    CHECK(elsewhere.moved && elsewhere.endpoint == first.endpoint && registry.findEndpoint(first.endpoint)->host == "10.0.0.2");
    CHECK(registry.devices().size() == 1 && registry.findEndpoint(manual)->host == "10.0.0.9");

    Device typed;
    typed.kind = Kind::OscQuery;
    typed.name = "10.0.0.9:80";
    typed.patches = {Patch{manual, Direction::Out, 1, 1, 1}};
    const auto id = registry.put(typed);
    CHECK(!pt::nameByServer(registry, manual, "") && !pt::nameByServer(registry, first.endpoint, "Other")); // announced: its name is its key
    CHECK(pt::nameByServer(registry, manual, "Console") && registry.findDevice(id)->name == "Console");
    CHECK(!pt::nameByServer(registry, manual, "Console"));
}

int main()
{
    announcedDevices();
    portsOutOfRange();
    store();
    connecting();
    movingAll();
    audio();
    freePorts();
    routing();
    notes();
    return pxs_test::finish("device_patching");
}
