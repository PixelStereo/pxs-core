#pragma once
// What comes in to the devices patched IN: which address of which device a received message is for, and its value there, in the device's
// native units. The other half of routing.h. The platform owns the sockets and the ports, and hands over what they receive.
#include <pxs/core/device/device.h>
#include <pxs/core/midi/message.h>
#include <pxs/core/osc/codec.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>

namespace pxs::core::device {

class Inputs
{
public:
    // An OSC device that declares no address takes any, up to this many: a sender that invents paths does not fill the memory
    static constexpr std::size_t kMaxOpenAddresses = 1024;

    explicit Inputs(const Registry &registry) : m_registry(registry) {} // which outlives it
    Inputs(const Inputs &) = delete;
    Inputs &operator=(const Inputs &) = delete;

    // Each value that came in. It may change the devices, or call forget() and clear(); it may not destroy this
    std::function<void(std::uint64_t device, const std::string &path, double value)> received;

    // A message heard on this UDP port: its first argument, when it is a number or a boolean
    void receiveOsc(std::uint16_t port, const osc::Message &message);
    // A message heard on the port of this endpoint. A fine control change is said at each of its halves
    void receiveMidi(std::uint64_t endpoint, const midi::Message &message);
    // The levels of a universe (application numbering, channel 1 at index 0). `heard`: this patch listens to where they come from.
    // Only what changed is said
    void receiveDmx(int universe, const std::uint8_t *levels, std::size_t size, const std::function<bool(const Patch &)> &heard);

    const double *value(std::uint64_t device, const std::string &path) const; // the last received; null: none
    void forget(std::uint64_t device);                                       // its values: it was removed, or patched elsewhere
    void portClosed(std::uint64_t endpoint) { m_controls.erase(endpoint); }  // a MIDI port: the halves of its fine controls are gone
    void clear();

private:
    using Controls = std::array<std::array<int, 64>, 16>; // by channel: the last value of the controls 0 to 63
    void store(std::uint64_t device, const std::string &path, double value);
    bool full(std::uint64_t device) const;

    const Registry &m_registry;
    std::map<std::uint64_t, Controls> m_controls; // by MIDI endpoint
    std::map<std::pair<std::uint64_t, std::string>, double> m_values;
};

} // namespace pxs::core::device
