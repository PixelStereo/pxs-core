#pragma once
// The ports of a device, handled for the user: nobody makes or removes an endpoint by hand. Choosing where a device is connected (an
// address, a MIDI port of the machine, an audio device) takes the endpoint that is already there for it, or makes it; an endpoint nothing
// is connected to goes. Audio endpoints are the exception: they are rows of their own (their level, their test signal), so they stay until
// they are removed.
// Several devices may share an endpoint: changing where one of them is connected never moves the others (see moveAll for when it should).
//
// The logic only, over a `Store` (store.h): what the machine has (the MIDI ports, the audio devices) is the platform's and is passed in; the
// words that say what an endpoint is are the application's.
#include <pxs/core/device/store.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pxs::core::device::patching {

// ---- the points of the transport, as they are described before there is an endpoint for them (named as the user sees them)
Endpoint osc(const std::string &host, int port);
Endpoint oscListen(int port);                   // every interface: what an OSC input listens on
Endpoint midi(const std::string &portName);     // a port of the machine; empty: the first one
Endpoint virtualMidi(const std::string &name);  // the application's own ports "<name> In" and "<name> Out"
Endpoint audio(const std::string &device);      // "@default": the system's

// The endpoint that is the same point of the transport (same kind, same key), 0: none
std::uint64_t find(const Directory &directory, const Endpoint &like);
// That one, or a new one made from `like`. 0: it cannot be made
std::uint64_t obtain(Store &store, const Endpoint &like);

// The devices that have a patch on the endpoint (by kind, then name)
std::vector<const Device *> users(const Directory &directory, std::uint64_t endpoint);
// Removes an endpoint made by hand when nothing uses it (an audio endpoint stays)
void prune(Store &store, std::uint64_t endpoint);

// ---- the connections of a device. False: refused (`Registry::patchProblem`, no such device), and nothing changed: an endpoint made for
// the connection is made no more
bool connect(Store &store, std::uint64_t device, const Endpoint &to, Direction direction, int channel = 1);
// One connection of this device goes to another endpoint (the others on the endpoint it leaves are not moved)
bool relink(Store &store, std::uint64_t device, const Patch &from, const Endpoint &to);
bool disconnect(Store &store, std::uint64_t device, const Patch &patch);
// Every device connected to `from` goes to `to`; `only` keeps it to the connections of one direction, `except` leaves one device as it is
void moveAll(Store &store, std::uint64_t from, std::uint64_t to, std::optional<Direction> only = std::nullopt, std::uint64_t except = 0);
// A device made by hand, and the endpoints only it used
void removeDevice(Store &store, std::uint64_t device);

// An audio endpoint is a row of its own: choosing another device of the machine keeps it and what is connected to it, unless there is
// already an endpoint for that device, which then takes the connections. The id of the endpoint that is left; 0: not an audio endpoint
std::uint64_t retargetAudio(Store &store, std::uint64_t endpoint, const std::string &device);

// ---- where to put a new one
int freeOscPort(const Directory &directory, Direction direction); // 9001, 9002… (inputs: 8001…): none that an endpoint uses
// The first MIDI port of the machine that no endpoint uses, else the first one; empty when the machine has none. `machine`: the names of
// the ports of the direction asked (inputs or outputs), in the order the machine has them
// An OSCQuery device the network announces. It is known by its name, which it keeps when its address moves; else it is added, a device
// and the endpoint it is patched on (not `manual`: they go with it)
struct Announced {
    std::uint64_t endpoint = 0;
    bool added = false, moved = false; // moved: its host or its port is another
};
Announced announced(Registry &registry, const std::string &name, const std::string &host, std::uint16_t port);
// A device made by hand on a server takes the name the server gives itself. False: nothing changed
bool nameByServer(Registry &registry, std::uint64_t endpoint, const std::string &name);

std::string freeMidiPort(const Directory &directory, const std::vector<std::string> &machine);

} // namespace pxs::core::device::patching
