#pragma once
// Where a value goes: the one decision about it, the same for every kind of device. A value for a device goes to every endpoint the
// device is patched on in that direction, unless what it is or what carries it is muted. The platform sends it there (sockets, MIDI ports,
// the DMX streams); what the bytes are is in device.h (`oscMessage`, `midiBytes`, `writeDmx`).
//
// Muting a kind stops what is of that kind: a muted OSC device is not sent to; a muted MIDI endpoint carries nothing, MTC included, and a
// timecode device whose MTC goes through it is silent on that endpoint only. What is muted stays as it is made (its endpoints, its patches).
#include <pxs/core/device/store.h>
#include <pxs/core/midi/message.h>

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace pxs::core::device {

// Which kinds are muted
class Mute
{
public:
    bool muted(Kind kind) const { return m_kinds.count(kind) > 0; }
    // True when it changed
    bool set(Kind kind, bool on) { return on ? m_kinds.insert(kind).second : m_kinds.erase(kind) > 0; }
    const std::set<Kind> &kinds() const { return m_kinds; }

private:
    std::set<Kind> m_kinds;
};

// Why a value goes nowhere
enum class Refusal {
    None,
    Gone,          // no such device
    Muted,         // its kind is muted, or the kind of every endpoint it is patched on
    SendsToNothing // no patch in that direction, on an endpoint that is there
};

// One place a value goes to: the patch, and the endpoint as it is now (a copy: opening a port may let the registry change meanwhile)
struct Target {
    Patch patch;
    Endpoint endpoint;
};

struct Plan {
    Refusal refusal = Refusal::None;
    std::vector<Target> targets; // in the order of the device's patches
    bool ok() const { return refusal == Refusal::None; }
};

// Where a value for the device goes in `direction`. An endpoint that is not there, or that the device may not be patched on, is passed
// over; a muted endpoint kind is passed over too, and said if it is all that was left.
Plan route(const Directory &directory, const Mute &mute, std::uint64_t device, Direction direction = Direction::Out);

// The notes a MIDI port has been told to start and not to end, so that muting a port, or losing it, never leaves one sounding. Each message sent
// is told to it; `release` gives the note offs for what is still sounding, and forgets it.
class SoundingNotes
{
public:
    struct Message {
        std::string port;
        midi::Bytes bytes;
    };

    void sent(const std::string &port, const midi::Bytes &bytes); // a note on starts one, a note off (or a note on of velocity 0) ends it
    std::vector<Message> release(const std::string &port);        // the note offs of one port
    std::vector<Message> releaseAll();
    void forget(const std::string &port); // the port is let go: nothing more can be sent there
    bool empty() const { return m_notes.empty(); }

private:
    std::map<std::string, std::set<std::pair<std::uint8_t, std::uint8_t>>> m_notes; // by port: the channel and the note
};

} // namespace pxs::core::device
