#pragma once
// The model of what an application drives, the same in every application. Three layers, kept apart:
//
//   Device    what an app addresses: an OSC namespace (its addresses, each a path, a tag and a range), a DMX fixture (its circuits,
//             each a channel offset on 8 or 16 bits), a MIDI instrument (its messages, each a channel, a kind and a number).
//   Endpoint  a point of the transport, IN or OUT: an OSC host and port, an OSCQuery server, a MIDI port, a DMX output. Its settings
//             (the network card, the protocol…) belong to the platform: an endpoint only has the identity the logic needs.
//   Patch     where a device is connected: a DMX fixture on a DMX output, in one of its universes, from a start address. An OSC or
//             MIDI device is patched on an endpoint of its kind. A device may have several patches.
//
// The logic only: the sockets, the DMX outputs, the MIDI ports and the discovery of OSCQuery servers are the platform's (pxs-qt).
//
// Values on the wire:
//   OSC       a message at the path, of the address's tag: f, d, i, h, T (on / off: on from the middle of the range).
//   DMX       one circuit of a fixture: 8 bits (0..255), or 16 bits on two consecutive channels, coarse then fine (0..65535). Its
//             channel is counted from the patch's start address, within the universe (1..512).
//   MIDI      a control change (14 bits: the MSB controller and the LSB controller 32 above it, if the platform sends both), a note
//             (its value is the velocity; 0 is a note off), a pitch bend (14 bits), or a program change (sent when the value reaches
//             the middle of its range), on the address's channel (1..16).
//   OSCQuery  its addresses are read from the server (pxs-core::tree's RemoteTree): they are not kept with the device.
#include <pxs/core/midi/message.h>
#include <pxs/core/osc/codec.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pxs::core::device {

// What a device drives, and what an endpoint carries
enum class Kind { OscQuery = 0, Osc, Dmx, Midi };
inline constexpr int kKindCount = 4;
// IN: values come in (received). OUT: values go out (sent)
enum class Direction { In = 0, Out = 1 };

std::string namespaceSegment(std::string_view name);
const char *key(Kind k);  // as saved: "oscquery", "osc", "dmx", "midi"
const char *name(Kind k); // "OSCQuery", "OSC", "DMX", "MIDI"
std::optional<Kind> kindFromKey(std::string_view key);
const char *key(Direction d); // "in", "out"
std::optional<Direction> directionFromKey(std::string_view key);

// The universes and channels of DMX, application numbering: a universe is 1..kMaxUniverse, a channel 1..512
inline constexpr int kMaxUniverse = 63999;
inline constexpr int kChannelCount = 512;

// A branch may also be a parameter. Its index refers to the input path list.
struct ParameterNode {
    std::optional<std::size_t> parameter;
    std::map<std::string, ParameterNode> children;
};

ParameterNode parameterTree(const std::vector<std::string> &paths);

// One parameter of a device: a number, or a switch, or a MIDI message, or a DMX circuit
struct Address {
    std::string path;        // what it is called in the device: "/mixer/fader/1" (OSC), "/dimmer" (DMX), "/pan" (MIDI, any name)
    double min = 0, max = 1; // OSC: the declared range
    char type = 'f';         // OSC: f, d, i, h or T
    int channel = 1;         // DMX: the circuit's channel within its fixture, 1..512 (1: the fixture's first channel)
    bool fine = false;       // DMX: 16 bits, on this channel (coarse) and the next (fine)
    int midiChannel = 1;     // MIDI: 1..16
    midi::Kind message = midi::Kind::ControlChange; // MIDI
    int number = 0;          // MIDI: the controller, the note or the program, 0..127
    bool operator==(const Address &o) const;
    bool operator!=(const Address &o) const { return !(*this == o); }
};

// A point of the transport. An IN or OUT endpoint of a kind: OSC and OSCQuery (a host and a port), MIDI (a port, by its name), DMX (a
// DMX output: its settings are the platform's, under the same id).
struct Endpoint {
    std::uint64_t id = 0; // 0: none yet (the registry gives it)
    Direction direction = Direction::Out;
    Kind kind = Kind::Osc;
    std::string name;
    bool manual = true;   // made by hand; an OSCQuery server found on the network is not, and is not saved
    std::string host;     // OSC, OSCQuery: a name or an address
    std::uint16_t port = 0; // OSC: the UDP port; OSCQuery: its HTTP port
    std::string midiPort; // MIDI: the port's name (empty: the first one)

    std::string key() const;
    // Why it cannot carry values, or empty: a host and a port (OSC, OSCQuery), a MIDI port named or the first (MIDI), a DMX output
    std::string validate() const;
    bool operator==(const Endpoint &o) const;
    bool operator!=(const Endpoint &o) const { return !(*this == o); }
};

// Where a DMX device is patched: on the DMX output `endpoint`, in `universe` (application numbering: the platform converts it to the
// protocol's), from the channel `start`
struct Patch {
    std::uint64_t endpoint = 0;
    int universe = 1;
    int start = 1;
    bool operator==(const Patch &o) const { return endpoint == o.endpoint && universe == o.universe && start == o.start; }
    bool operator!=(const Patch &o) const { return !(*this == o); }
};

struct Device {
    std::uint64_t id = 0; // 0: none yet (the registry gives it)
    Kind kind = Kind::Osc;
    std::string name;
    bool manual = true;   // made by hand; an OSCQuery device found on the network is not, and is not saved
    std::vector<Address> addresses; // OSCQuery: none (they are read from the server)
    std::vector<Patch> patches;     // DMX: one or more (a fixture may be on several outputs). OSC, MIDI: its endpoints are the patches' ids

    const Address *address(std::string_view path) const;
    // What it is, for its id across launches: its kind and its name (an OSCQuery server found on the network: its name)
    std::string key() const;
    // Why it cannot send, or empty: addresses that start with '/' and are not twice the same, MIDI channels and numbers within their
    // ranges, DMX circuits that fit in the 512 channels from each patch's start, patches within the universe and channel ranges
    std::string validate() const;
    // The DMX channels it takes from its start address: its highest channel (1: one channel), 0 for another kind
    int footprint() const;
    bool operator==(const Device &o) const;
    bool operator!=(const Device &o) const { return !(*this == o); }
};

// A device made by hand, of a kind, with the usual starting address for it; OSCQuery: none (it is found, or made from its server)
std::optional<Device> defaultDevice(Kind kind);
// An endpoint made by hand of a kind and a direction, with the usual host and port (OSC: 127.0.0.1:9001); DMX and MIDI: the first port
std::optional<Endpoint> defaultEndpoint(Kind kind, Direction direction);

// ---- what a value is on the wire

// The value as 0..1 of the address's range (clamped; an empty range: 0)
double unit(const Address &a, double value);
// The maximum native value of a control. Program Change is a 0/1 trigger.
int nativeMaximum(Kind kind, const Address &address);

// OSC: the message of a value at a path, of a tag (f, d, i, h, T; another tag is sent as f)
osc::Message oscMessage(const std::string &path, char type, double value);
// At a declared address: its path and its tag
osc::Message oscMessage(const Address &a, double value);

// DMX: the channels a circuit takes in its universe for a patch: {first, width}, first 1..512; {0, 0} when it does not fit
std::pair<int, int> dmxChannels(const Device &d, const Patch &p, const Address &a);
// The bytes of a value in native DMX units: one (8 bits) or two, coarse then fine (16 bits)
std::vector<std::uint8_t> dmxBytes(const Address &a, double value);
// Writes the value in a universe buffer (`size` bytes, channel 1 at index 0); false when it does not fit
bool writeDmx(const Device &d, const Patch &p, const Address &a, double value, std::uint8_t *universe, std::size_t size);

// MIDI: the message of a value in native MIDI units on the address's channel (empty: nothing to send, a program change below the middle
// of its range)
midi::Bytes midiBytes(const Address &a, double value);

// ---- saved

std::string toJson(const Device &d);
// A text that is not a device gives none; what is missing takes its default
std::optional<Device> fromJson(const std::string &json);
std::string toJson(const Endpoint &e);
std::optional<Endpoint> endpointFromJson(const std::string &json);

// Two circuits of two fixtures on the same channel of the same universe of the same DMX output
struct DmxOverlap {
    std::uint64_t endpoint = 0;
    int universe = 0;
    int channel = 0; // the first channel both take
    std::uint64_t first = 0, second = 0; // the devices' ids
};

// The devices and the endpoints of an application by their id, an id kept for each one by what it is (a device or an endpoint that
// comes back, or is read from a show file, gets the id it had). Ids are shared between both: 0 is none.
class Registry
{
public:
    // The id kept for this key (a new one the first time)
    std::uint64_t idFor(const std::string &key);

    // Adds a device or an endpoint, or replaces the one of its id. Without an id it takes the one of its key. Its id
    std::uint64_t put(Device d);
    std::uint64_t put(Endpoint e);
    bool remove(std::uint64_t id); // its id stays kept for its key
    Device *findDevice(std::uint64_t id);
    const Device *findDevice(std::uint64_t id) const;
    Endpoint *findEndpoint(std::uint64_t id);
    const Endpoint *findEndpoint(std::uint64_t id) const;
    // Devices: OSCQuery, OSC, DMX, MIDI, each by name. Endpoints: IN then OUT, then kind and name
    std::vector<const Device *> devices() const;
    std::vector<const Endpoint *> endpoints() const;
    // Two DMX circuits on the same channel of the same universe of one output
    std::vector<DmxOverlap> dmxOverlaps() const;

    // A value about to be sent: false when it is the one sent there last (OSC and MIDI need not send it again; DMX streams its universe
    // anyway). The value is then the last one sent
    bool changed(std::uint64_t id, const std::string &path, double value);
    // The last value sent there (none: nothing yet)
    std::optional<double> last(std::uint64_t id, const std::string &path) const;
    void forgetSent(std::uint64_t id); // a device that came back, or was edited: the next values are sent

    // The devices and the endpoints made by hand, and the ids of every key, as JSON; and back (replaces them; false: not a registry)
    std::string toJson() const;
    bool fromJson(const std::string &json);

private:
    std::map<std::uint64_t, Device> m_devices;
    std::map<std::uint64_t, Endpoint> m_endpoints;
    std::map<std::string, std::uint64_t> m_ids; // key -> id
    std::uint64_t m_next = 1;
    std::map<std::pair<std::uint64_t, std::string>, double> m_last;
};

} // namespace pxs::core::device
