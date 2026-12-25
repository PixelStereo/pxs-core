// Devices, endpoints and patches: what a value is on the wire of each kind (OSC tags, DMX 8 and 16 bits, MIDI), the checks, the JSON,
// the DMX overlaps, the ids kept by key
#include "check.h"

#include <limits>

#include <pxs/core/device/device.h>
#include <pxs/core/device/dmx_state.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <ctime>
#include <string>
#include <variant>

using namespace pxs::core;
using namespace pxs::core::device;

namespace {

Address at(const std::string &path, double min = 0, double max = 1)
{
    Address a;
    a.path = path;
    a.min = min;
    a.max = max;
    return a;
}

void kinds()
{
    for (int i = 0; i < kKindCount; ++i) CHECK(kindFromKey(key(Kind(i))) == Kind(i));
    CHECK(std::string(name(Kind::OscQuery)) == "OSCQuery");
    CHECK(!kindFromKey("artnet"));
}

void parameterPaths()
{
    const auto tree = parameterTree({"/mixer/fader/2", "/transport/play", "/mixer", "/mixer/fader/1"});
    CHECK(tree.children.size() == 2);
    const auto &mixer = tree.children.at("mixer");
    CHECK(mixer.parameter == 2);
    const auto &faders = mixer.children.at("fader").children;
    CHECK(faders.at("1").parameter == 3 && faders.at("2").parameter == 0);
    CHECK(tree.children.at("transport").children.at("play").parameter == 1);
    const auto delimiters = parameterTree({"/", "/color", "/color/"});
    CHECK(delimiters.parameter == 0);
    CHECK(delimiters.children.at("color").parameter == 1);
    CHECK(delimiters.children.at("color").children.at("").parameter == 2);
}

void oscOut()
{
    const auto f = oscMessage("/a", 'f', 0.25);
    CHECK(f.address == "/a" && f.types == "f" && std::get<float>(f.args[0]) == 0.25f);
    const auto i = oscMessage("/count", 'i', 1.6);
    CHECK(i.types == "i" && std::get<std::int32_t>(i.args[0]) == 2);
    CHECK(std::get<std::int32_t>(oscMessage("/big", 'i', 1e12).args[0]) == 2147483647); // held within an int32
    CHECK(oscMessage("/on", 'T', 0.7).types == "T" && oscMessage("/on", 'T', 0.2).types == "F");
    CHECK(oscMessage("/d", 'd', 0.1).types == "d" && oscMessage("/x", 's', 1).types == "f"); // another tag: f
    CHECK(std::get<float>(oscMessage("/nan", 'f', std::nan("")).args[0]) == 0.0f);

    Address sw = at("/switch", 0, 10);
    sw.type = 'T';
    CHECK(oscMessage(sw, 6).types == "T" && oscMessage(sw, 4).types == "F"); // on from the middle of its range
    Address n = at("/n", 0, 100);
    n.type = 'i';
    CHECK(std::get<std::int32_t>(oscMessage(n, 42.4).args[0]) == 42); // the value as it is, not 0..1
}

void dmxOut()
{
    Device d;
    d.kind = Kind::Dmx;
    d.name = "Spot";
    Address dimmer = at("/dimmer");
    dimmer.channel = 1;
    Address pan = at("/pan");
    pan.channel = 2;
    pan.fine = true;
    d.addresses = {dimmer, pan};
    Patch p;
    p.endpoint = 5;
    p.universe = 2;
    p.start = 10;
    d.patches = {p};

    CHECK(dmxBytes(dimmer, 1) == std::vector<std::uint8_t>{1});
    CHECK(dmxBytes(dimmer, 256) == std::vector<std::uint8_t>{255}); // clamped
    CHECK(dmxBytes(pan, 32768) == (std::vector<std::uint8_t>{128, 0})); // 32768: coarse then fine
    CHECK(dmxBytes(pan, 65535) == (std::vector<std::uint8_t>{255, 255}));
    CHECK(dmxBytes(pan, -270) == (std::vector<std::uint8_t>{0, 0}));
    CHECK(dmxBytes(pan, 300) == (std::vector<std::uint8_t>{0x01, 0x2C})); // 300 = 0x012C

    CHECK(dmxChannels(d, p, dimmer) == std::make_pair(10, 1));
    CHECK(dmxChannels(d, p, pan) == std::make_pair(11, 2));
    std::array<std::uint8_t, 512> universe{};
    CHECK(writeDmx(d, p, dimmer, 255, universe.data(), universe.size()));
    CHECK(writeDmx(d, p, pan, 65535, universe.data(), universe.size()));
    CHECK(universe[9] == 255 && universe[10] == 255 && universe[11] == 255 && universe[8] == 0 && universe[12] == 0);
    CHECK(d.footprint() == 3);
    CHECK(d.validate().empty());

    // The same fixture on a second output at another start address: its own channels there
    Patch second;
    second.endpoint = 6;
    second.universe = 1;
    second.start = 100;
    d.patches.push_back(second);
    CHECK(dmxChannels(d, second, pan) == std::make_pair(101, 2));

    // A 16-bit circuit does not cross the end of its universe
    Patch last;
    last.start = 511;
    d.patches = {last};
    CHECK(dmxChannels(d, last, pan) == std::make_pair(0, 0));
    CHECK(!writeDmx(d, last, pan, 0, universe.data(), universe.size()));
    CHECK(!d.validate().empty());
    last.start = 510;
    d.patches = {last};
    CHECK(d.validate().empty());
    Patch bad = last;
    bad.universe = -1;
    d.patches = {bad};
    CHECK(!d.validate().empty());
    bad.universe = 1;
    bad.start = 513;
    d.patches = {bad};
    CHECK(!d.validate().empty());
}

void midiOut()
{
    Address cc = at("/fader");
    cc.number = 7;
    cc.midiChannel = 2;
    CHECK(midiBytes(cc, 1) == (midi::Bytes{0xB1, 7, 1}));
    cc.fine = true;
    CHECK(nativeMaximum(Kind::Midi, cc) == 16383);
    CHECK(midiBytes(cc, 8209) == (midi::Bytes{0xB1, 7, 64, 0xB1, 39, 17}));
    Address note = at("/hit");
    note.message = midi::Kind::Note;
    note.number = 60;
    note.midiChannel = 2;
    CHECK(midiBytes(note, 127) == (midi::Bytes{0x91, 60, 127}));
    CHECK(midiBytes(note, 0) == midi::noteOff(2, 60));
    Address bend = at("/bend");
    bend.message = midi::Kind::PitchBend;
    bend.midiChannel = 2;
    CHECK(midiBytes(bend, 8191.5) == midi::pitchBend(2, 0.5));
    Address program = at("/scene");
    program.message = midi::Kind::ProgramChange;
    program.number = 5;
    program.midiChannel = 2;
    CHECK(midiBytes(program, 1) == (midi::Bytes{0xC1, 5}));
    CHECK(midiBytes(program, 0.2).empty());
}

void checks()
{
    Device osc;
    osc.kind = Kind::Osc;
    CHECK(osc.validate().empty()); // no address: open, any path
    osc.addresses = {at("/a"), at("/a")};
    CHECK(!osc.validate().empty()); // twice
    osc.addresses = {at("a")};
    CHECK(!osc.validate().empty()); // no '/'
    Device midi;
    midi.kind = Kind::Midi;
    Address channel = at("/x");
    channel.midiChannel = 17;
    midi.addresses = {channel};
    CHECK(!midi.validate().empty());

    Endpoint out = *defaultEndpoint(Kind::Osc);
    CHECK(out.validate().empty() && out.port == 9001);
    out.host.clear();
    CHECK(!out.validate().empty());
    CHECK(!defaultEndpoint(Kind::Timecode) && !defaultEndpoint(Kind::OscQuery)); // a device, and found on the network
    Endpoint audio = *defaultEndpoint(Kind::Audio);
    CHECK(audio.validate().empty() && audio.audioDevice == "@default");
    audio.audioDevice.clear();
    CHECK(!audio.validate().empty());
    Endpoint timecode;
    timecode.kind = Kind::Timecode;
    CHECK(!timecode.validate().empty()); // a timecode is a device, not an endpoint
}

void json()
{
    Device d;
    d.id = 7;
    d.kind = Kind::Dmx;
    d.name = "Spot";
    Address pan = at("/pan");
    pan.channel = 3;
    pan.fine = true;
    d.addresses = {pan};
    d.patches = {Patch{4, Direction::Out, 2, 33}, Patch{9, Direction::In, 1, 1}};
    const auto back = fromJson(toJson(d));
    CHECK(back && *back == d);

    Device m;
    m.kind = Kind::Midi;
    m.name = "Synth";
    Address note = at("/hit");
    note.message = midi::Kind::Note;
    note.number = 36;
    note.midiChannel = 3;
    m.addresses = {note};
    CHECK(fromJson(toJson(m)) == m);

    Endpoint e = *defaultEndpoint(Kind::Audio);
    e.id = 3;
    e.audioDevice = "Scarlett 2i2";
    const auto endpoint = endpointFromJson(toJson(e));
    CHECK(endpoint && *endpoint == e && endpoint->audioDevice == "Scarlett 2i2");

    CHECK(!fromJson("not json") && !fromJson("{\"kind\":\"laser\"}"));
    const auto wrongType = fromJson("{\"kind\":\"osc\",\"name\":3}"); // a member of another type: its default
    CHECK(wrongType && wrongType->name.empty());
    const auto partial = fromJson("{\"kind\":\"osc\",\"name\":\"A\"}");
    CHECK(partial && partial->addresses.empty() && partial->patches.empty());
}

void overlaps()
{
    Registry r;
    Device spot;
    spot.kind = Kind::Dmx;
    spot.name = "Spot";
    spot.addresses = {at("/dimmer")};
    spot.patches = {Patch{5, Direction::Out, 1, 10}};
    Device wash = spot;
    wash.name = "Wash"; // the same channel of the same universe of the same output
    Device elsewhere = spot;
    elsewhere.name = "Elsewhere";
    elsewhere.patches = {Patch{5, Direction::Out, 2, 10}}; // another universe: no overlap
    r.put(spot);
    r.put(wash);
    r.put(elsewhere);
    const auto overlapped = r.dmxOverlaps();
    CHECK(overlapped.size() == 1 && overlapped.front().endpoint == 5 && overlapped.front().universe == 1 && overlapped.front().channel == 10);
}

void registry()
{
    Registry r;
    Device a;
    a.kind = Kind::Osc;
    a.name = "Mixer";
    const auto id = r.put(a);
    CHECK(id == 1 && r.findDevice(id) && r.findDevice(id)->name == "Mixer");

    Endpoint out;
    out.kind = Kind::Osc;
    out.host = "10.0.0.2";
    out.port = 8000;
    const auto eid = r.put(out);
    CHECK(eid == 2 && r.findEndpoint(eid) && r.findEndpoint(eid)->host == "10.0.0.2");
    CHECK(r.endpoints().size() == 1 && r.devices().size() == 1);

    Device found;
    found.kind = Kind::OscQuery;
    found.name = "Video";
    found.manual = false;
    const auto vid = r.put(found);
    CHECK(vid == 3);
    CHECK(r.devices().front()->kind == Kind::OscQuery); // OSCQuery first

    // Gone and found again: the same id
    CHECK(r.remove(vid) && !r.findDevice(vid));
    CHECK(r.put(found) == vid);

    // Sent again only when it changed
    CHECK(r.changed(id, "/a", 0.5) && !r.changed(id, "/a", 0.5) && r.changed(id, "/a", 0.6));
    CHECK(r.last(id, "/a") == 0.6 && !r.last(id, "/b"));
    r.forgetSent(id);
    CHECK(r.changed(id, "/a", 0.6));

    // Saved: the things made by hand and every id; read back, the ones found on the network stay, the ids are the same
    const std::string saved = r.toJson();
    Registry other;
    CHECK(other.fromJson(saved));
    CHECK(other.devices().size() == 1 && other.endpoints().size() == 1 && other.findEndpoint(eid)->host == "10.0.0.2");
    CHECK(other.put(found) == vid);
    Device next;
    next.kind = Kind::Midi;
    next.name = "New";
    CHECK(other.put(next) == 4); // past every id kept
    CHECK(!other.fromJson("[]") && other.devices().size() == 3); // not a registry: nothing changes
}

void patchRules()
{
    // The one table: which kinds may be patched on which endpoint, in which direction
    CHECK(allowed(Kind::Midi, Kind::Midi, Direction::In) && allowed(Kind::Midi, Kind::Midi, Direction::Out));
    CHECK(allowed(Kind::Osc, Kind::Osc, Direction::In) && !allowed(Kind::Osc, Kind::Midi, Direction::Out));
    CHECK(allowed(Kind::Dmx, Kind::Dmx, Direction::Out) && !allowed(Kind::Dmx, Kind::Audio, Direction::Out));
    CHECK(!allowed(Kind::OscQuery, Kind::Osc, Direction::Out)); // an OSCQuery server is patched on its own kind
    CHECK(allowed(Kind::Timecode, Kind::Midi, Direction::Out) && allowed(Kind::Timecode, Kind::Audio, Direction::In)); // MTC, LTC
    CHECK(allowed(Kind::Timecode, Kind::Dmx, Direction::In)); // Art-Net's, received only
    CHECK(!allowed(Kind::Timecode, Kind::Dmx, Direction::Out) && !allowed(Kind::Audio, Kind::Audio, Direction::Out));

    Registry r;
    Endpoint midi = *defaultEndpoint(Kind::Midi);
    midi.midiPort = "IAC";
    const auto midiId = r.put(midi);
    Endpoint audio = *defaultEndpoint(Kind::Audio);
    audio.audioDevice = "Scarlett";
    const auto audioId = r.put(audio);

    Device tc;
    tc.kind = Kind::Timecode;
    tc.name = "Show clock";
    tc.patches = {Patch{midiId, Direction::Out, 1, 1, 1}, Patch{audioId, Direction::Out, 1, 1, 2}};
    CHECK(r.patchProblem(tc).empty());
    tc.patches.push_back(Patch{audioId, Direction::In, 1, 1, 1}); // read LTC from the same device: allowed
    CHECK(r.patchProblem(tc).empty());
    tc.patches = {Patch{audioId, Direction::Out, 1, 1, 0}};
    CHECK(!r.patchProblem(tc).empty()); // channels start at 1

    Device spot;
    spot.kind = Kind::Dmx;
    spot.patches = {Patch{midiId, Direction::Out, 1, 1, 1}};
    CHECK(!r.patchProblem(spot).empty()); // a DMX fixture on a MIDI port
    spot.patches = {Patch{99, Direction::Out, 1, 1, 1}};
    CHECK(r.patchProblem(spot).empty()); // the output is not there yet: offline, not invalid

    Device keyboard;
    keyboard.kind = Kind::Midi;
    keyboard.patches = {Patch{audioId, Direction::Out, 1, 1, 1}};
    CHECK(!r.patchProblem(keyboard).empty());
}

void renamed()
{
    Registry r;
    Device a;
    a.kind = Kind::Dmx;
    a.name = "A";
    const auto first = r.put(a);
    Device b = *r.findDevice(first);
    b.name = "B"; // renamed
    CHECK(r.put(b) == first);
    const auto second = r.put(a); // a new "A"
    CHECK(second != first && r.devices().size() == 2 && r.findDevice(first) && r.findDevice(first)->name == "B");
    const std::string saved = r.toJson();
    CHECK(saved.find("\"dmx:A\":" + std::to_string(second)) != std::string::npos);
    CHECK(saved.find("\"dmx:B\":" + std::to_string(first)) != std::string::npos);
    CHECK(saved.find("\"dmx:A\":" + std::to_string(first)) == std::string::npos);

    // A text that kept an old key for an id now another device's: that key gets a new id
    Registry stale;
    CHECK(stale.fromJson("{\"devices\":[{\"id\":1,\"kind\":\"dmx\",\"name\":\"B\"}],\"ids\":{\"dmx:A\":1,\"dmx:B\":1}}"));
    const auto again = stale.put(a);
    CHECK(again != 1 && stale.findDevice(1) && stale.findDevice(1)->name == "B");
}

void virtualMidi()
{
    Endpoint own;
    own.kind = Kind::Midi;
    own.name = "Show Midi";
    own.midiPort = kVirtualMidiPort;
    CHECK(own.isVirtual() && own.validate().empty());
    CHECK(virtualPortName(own, Direction::In) == "Show Midi In");
    CHECK(virtualPortName(own, Direction::Out) == "Show Midi Out");
    CHECK(own.key() == "midi:@virtual:Show Midi");

    // A port of the machine is not virtual, and has no virtual name
    Endpoint port = own;
    port.midiPort = "IAC Bus 1";
    CHECK(!port.isVirtual() && virtualPortName(port, Direction::Out).empty() && port.key() == "midi:IAC Bus 1");
    // Only MIDI is virtual
    Endpoint osc = own;
    osc.kind = Kind::Osc;
    CHECK(!osc.isVirtual());
    // Others see it by its name: it needs one
    Endpoint unnamed = own;
    unnamed.name.clear();
    CHECK(!unnamed.validate().empty());

    // Two virtual endpoints are two endpoints, each with its id
    Registry r;
    Endpoint other = own;
    other.name = "Show Midi 2";
    const auto first = r.put(own);
    const auto second = r.put(other);
    CHECK(first != second && r.endpoints().size() == 2);
    // Saved and read back: still virtual, the same id
    Registry back;
    CHECK(back.fromJson(r.toJson()));
    CHECK(back.findEndpoint(first) && back.findEndpoint(first)->isVirtual() && back.findEndpoint(first)->name == "Show Midi");
    // Allowed IN and OUT, MIDI and timecode alike
    for (Direction d : {Direction::In, Direction::Out}) CHECK(allowed(Kind::Midi, Kind::Midi, d) && allowed(Kind::Timecode, Kind::Midi, d));
}

// Removed, then put back as it was (an undo): the same id, its patches as they were
void restored()
{
    Registry r;
    Endpoint port;
    port.kind = Kind::Midi;
    port.name = "Show Midi";
    port.midiPort = kVirtualMidiPort;
    const auto eid = r.put(port);
    Device d = *defaultDevice(Kind::Midi);
    d.name = "Show Midi";
    d.patches = {Patch{eid, Direction::In}, Patch{eid, Direction::Out}};
    const auto id = r.put(d);
    const Device kept = *r.findDevice(id);
    const Endpoint keptPort = *r.findEndpoint(eid);
    Device other;
    other.kind = Kind::Osc;
    other.name = "Other";
    r.put(other);

    CHECK(r.remove(id) && r.remove(eid));
    CHECK(r.put(keptPort) == eid && r.put(kept) == id);
    CHECK(*r.findDevice(id) == kept && *r.findEndpoint(eid) == keptPort);
    // A new device after that does not take a restored id
    Device later;
    later.kind = Kind::Osc;
    later.name = "Later";
    const auto lid = r.put(later);
    CHECK(lid != id && lid != eid);
}

// A number that does not fit the integer it is read as (a file or a network peer wrote it) is the default: never converted blindly
void numbersPastTheirType()
{
    const auto d = fromJson(R"({"id": 1, "kind": "dmx", "name": "x",
        "addresses": [{"path": "a", "channel": 1e300, "midi_channel": -1e300, "number": 1e40}],
        "patches": [{"endpoint": 1, "universe": 1e30, "start": -1e30, "channel": 3e9}]})");
    CHECK(d && d->addresses.size() == 1);
    CHECK(d->addresses[0].channel == 1 && d->addresses[0].midiChannel == 1 && d->addresses[0].number == 0);
    CHECK(d->patches.size() == 1 && d->patches[0].universe == 1 && d->patches[0].start == 1 && d->patches[0].channel == 1);
    const auto e = fromJson(R"({"id": 18446744073709551615, "kind": "osc", "name": "y", "addresses": [{"path": "p", "channel": 7.9}]})");
    CHECK(e && e->id == 18446744073709551615ull && e->addresses[0].channel == 7); // what fits is kept (a fraction is cut)
}

// A show file with many devices is read in time proportional to its size: every id it holds is kept in a lookup, not found by a walk
// (it was a walk per device: 80 000 devices took over a minute). The test compares two sizes, not a clock
void aBigShowFileLoadsInLinearTime()
{
    const auto load = [](int n) {
        std::string doc = R"({"devices":[)";
        for (int i = 1; i <= n; ++i)
            doc += std::string(i > 1 ? "," : "") + R"({"kind":"osc","id":)" + std::to_string(i) + R"(,"name":"d)" + std::to_string(i) + R"("})";
        doc += R"(],"endpoints":[],"ids":{}})";
        Registry r;
        const auto start = std::clock(); // this program's time: a machine busy elsewhere does not count
        CHECK(r.fromJson(doc));
        CHECK(r.devices().size() == std::size_t(n));
        return std::max(1.0, 1000.0 * double(std::clock() - start) / CLOCKS_PER_SEC);
    };
    // Sixteen times the devices: about sixteen times the time (a walk each gives 256). The best of a few tries, when the first is not enough
    double small = load(4000), big = load(64000);
    for (int again = 0; again < 4 && big >= small * 64; ++again) {
        small = std::min(small, load(4000));
        big = std::min(big, load(64000));
    }
    CHECK(big < small * 64);
}

// A project read back keeps what was found on the network: the patches of a found device follow its endpoint to the new id
void foundThingsFollowTheirIds()
{
    Registry r;
    Endpoint live;
    live.kind = Kind::OscQuery;
    live.name = "live";
    live.manual = false;
    live.id = r.put(live);
    CHECK(live.id == 1);
    Device found;
    found.kind = Kind::OscQuery;
    found.name = "live";
    found.manual = false;
    found.patches = {Patch{live.id, Direction::Out, 1, 1, 1}};
    r.put(found);
    CHECK(r.fromJson(R"({"endpoints":[{"id":1,"kind":"osc","name":"other","host":"10.0.0.9","port":9000}],"ids":{}})"));
    const Endpoint *other = r.findEndpoint(1);
    CHECK(other && other->name == "other");
    bool seen = false;
    for (const Device *d : r.devices())
        if (!d->manual && d->name == "live") {
            seen = true;
            const Endpoint *to = r.findEndpoint(d->patches.front().endpoint);
            CHECK(to && to->name == "live");
        }
    CHECK(seen);
}

// An id is one thing's: the same id for a device and an endpoint is refused, and a put never shares it
void anIdIsOneThings()
{
    Registry r;
    CHECK(!r.fromJson(R"({"devices":[{"id":1,"kind":"osc","name":"d"}],"endpoints":[{"id":1,"kind":"osc","name":"e","port":1}]})"));
    CHECK(r.devices().empty() && r.endpoints().empty());
    Endpoint e;
    e.kind = Kind::Osc;
    e.name = "e";
    e.port = 1;
    const auto eid = r.put(e);
    Device d;
    d.kind = Kind::Osc;
    d.name = "d";
    d.id = eid;
    const auto did = r.put(d);
    CHECK(did != eid && r.findEndpoint(eid) && r.findDevice(did));
    CHECK(r.remove(did) && r.findEndpoint(eid));
    // One called as the endpoint it is on is another thing too: a MIDI device named after its port, a server found on the network and its device
    for (const Kind kind : {Kind::Midi, Kind::OscQuery}) {
        Registry same;
        Endpoint port;
        port.kind = kind;
        port.name = port.midiPort = "Launchpad";
        port.host = "10.0.0.2", port.port = 9000;
        port.manual = kind == Kind::Midi;
        Device on;
        on.kind = kind;
        on.name = "Launchpad";
        on.manual = port.manual;
        const auto portId = same.put(port), deviceId = same.put(on);
        CHECK(portId != deviceId);
        CHECK(same.remove(deviceId) && same.findEndpoint(portId) && !same.findDevice(deviceId));
        CHECK(same.put(on) == deviceId && same.put(port) == portId); // each finds its own again
        if (port.manual) {
            Registry read;
            CHECK(read.fromJson(same.toJson()) && read.findEndpoint(portId) && read.findDevice(deviceId));
        }
        Device renamed = on; // a device that takes the name of its port leaves the port its own
        renamed.id = deviceId;
        same.put(renamed);
        CHECK(same.remove(portId) && same.put(port) == portId);
    }
}

// A text that is not a good registry changes nothing
void aBadTextChangesNothing()
{
    Registry r;
    Device d;
    d.kind = Kind::Osc;
    d.name = "kept";
    r.put(d);
    const std::string before = r.toJson();
    for (const char *bad : {R"({"devices":"oops","endpoints":false})", R"({"devices":[3]})", R"({"endpoints":[{"kind":"laser"}]})",
                            R"({"ids":[]})", R"({"ids":{"a":-1}})", "[]", "nope"}) {
        CHECK(!r.fromJson(bad));
        CHECK(r.toJson() == before);
    }
}

} // namespace

static void aNameThatIsNotUtf8IsSaved()
{
    Device d;
    d.kind = Kind::Osc;
    d.name = "caf\xe9"; // Latin-1
    d.manual = true;
    Registry reg;
    reg.put(d);
    Registry back;
    CHECK(back.fromJson(reg.toJson()));
    CHECK(back.devices().size() == 1 && back.devices()[0]->name == "caf\xef\xbf\xbd");
    CHECK(fromJson(toJson(d)).has_value());
}

// Past the largest id, which a file may hold, the ids start again: none is given 0, which is no one
static void theLargestIdIsNotFollowedByNone()
{
    Registry registry;
    Device last;
    last.kind = Kind::Osc;
    last.name = "last";
    last.id = std::numeric_limits<std::uint64_t>::max() - 1;
    registry.put(last);
    for (const char *name : {"a", "b", "c"}) {
        Endpoint next;
        next.kind = Kind::Midi;
        next.name = name;
        CHECK(registry.put(next) != 0);
    }
    CHECK_EQ(registry.endpoints().size(), std::size_t(3));
}

int main()
{
    aNameThatIsNotUtf8IsSaved();
    theLargestIdIsNotFollowedByNone();
    {
        Registry reg;
        Device fixture;
        fixture.kind = Kind::Dmx;
        fixture.name = "Wide";
        fixture.patches = {Patch{7, Direction::Out, 1, 1, 1}};
        for (int i = 0; i < 64; ++i) {
            Address a;
            a.path = "/" + std::to_string(i);
            a.channel = std::max(1, i);
            fixture.addresses.push_back(a);
        }
        fixture.id = reg.put(fixture);
        DmxState levels;
        levels.configure(reg, {7});
        CHECK(levels.send(fixture.id, "/0", 255));
        CHECK(levels.send(fixture.id, "/1", 0));
        CHECK(levels.render().at({7, 1})[0] == 0);
        CHECK(levels.send(fixture.id, "/0", 255));
        CHECK(levels.render().at({7, 1})[0] == 255);
        fixture.addresses.erase(fixture.addresses.begin());
        reg.put(fixture);
        levels.configure(reg, {7});
        CHECK(!levels.value(fixture.id, "/0"));
        CHECK(levels.render().at({7, 1})[0] == 0);
    }
    foundThingsFollowTheirIds();
    anIdIsOneThings();
    aBadTextChangesNothing();
    aBigShowFileLoadsInLinearTime();
    kinds();
    parameterPaths();
    oscOut();
    dmxOut();
    midiOut();
    checks();
    json();
    overlaps();
    registry();
    renamed();
    patchRules();
    virtualMidi();
    restored();
    numbersPastTheirType();
    return pxs_test::finish("device");
}
