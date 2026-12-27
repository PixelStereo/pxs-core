#pragma once
// A DMX console without a desk: fixtures patched on Art-Net and sACN outputs, played over OSC and OSCQuery or from a MIDI controller,
// through mappings and their filters, with presets, fades and a project file.
//
//   /<fixture>/<circuit>  f  read/write  0..1, each circuit of each fixture, on 8 or 16 bits ("/front/dimmer")
//   /master               f  read/write  0..1, scales the light: the dimmers of a fixture, or all it has when it has none
//   /blackout             T  read/write  the dark, whatever the levels are; nothing is lost
//   /preset/store         s  action      keeps the levels under that name
//   /preset/recall        s  action      goes to them, in /preset/fade seconds
//   /preset/fade          f  read/write  0..60
//
// A mapping drives any of them: app().map(interaction::fromController(7), "/front/dimmer").
#include <pxs/core/app/app.h>
#include <pxs/core/device/dmx_state.h>
#include <pxs/core/dmx/output.h>
#include <pxs/core/midi/ports.h>
#include <pxs/core/net/dmx_sender.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::apps {

class DmxConsole {
public:
    // What is patched: fixed for the life of the console (another patch is another console)
    struct Patch {
        core::device::Registry registry;        // the fixtures, and an endpoint of kind Dmx for each output
        std::vector<core::dmx::Output> outputs; // each under its endpoint's id

        std::uint64_t addOutput(core::dmx::Output output); // its id
        // A fixture whose circuits follow each other from the channel `start`: "dimmer", "red"… or "pan:16" for two channels
        std::uint64_t addFixture(const std::string &name, std::uint64_t output, int universe, int start,
                                 const std::vector<std::string> &circuits);
        std::string problem(const core::device::Device &fixture) const; // why it cannot be lit as it is patched, or empty
    };

    DmxConsole(const std::string &name, const core::app::Options &options, Patch patch);
    ~DmxConsole();
    DmxConsole(const DmxConsole &) = delete;
    DmxConsole &operator=(const DmxConsole &) = delete;

    core::app::App &app() { return m_app; }
    const core::net::DmxSender &sender() const { return m_sender; }
    const Patch &patch() const { return m_patch; }
    const std::vector<std::string> &levels() const { return m_paths; } // the addresses of the circuits
    core::dmx::Universes universes();                                  // what is on the stage now, the master and the blackout applied
    // The fixtures of a project that nothing reaches, each with why: it opens all the same, and they are to be patched again
    std::vector<std::string> problems() const;
    std::function<void(const std::string &output, const std::string &error)> sendingFailed; // told when the error of an output changes
    void listenToMidi();                                               // every MIDI input of the machine, while a mapping wants one

    // The patch, and everything the App keeps (levels, presets, mappings with their filters)
    std::string toJson() const;
    static std::unique_ptr<DmxConsole> fromJson(std::string_view json, const std::string &name, const core::app::Options &options,
                                                std::string *error = nullptr);

private:
    struct Circuit {
        std::uint64_t device;
        std::string address;
        core::app::Number *value;
        double full; // its highest value on the wire: 255, or 65535 on two channels
        bool light;  // the master scales it
    };
    void touched(); // the levels go out once the messages at hand are read, however many they are
    void send();

    core::app::App m_app;
    Patch m_patch;
    core::device::DmxState m_state;
    core::net::DmxSender m_sender;
    std::vector<Circuit> m_circuits;
    std::vector<std::string> m_paths;
    core::app::Number *m_master = nullptr, *m_fade = nullptr;
    core::app::Switch *m_blackout = nullptr;
    int m_pending = 0;
    std::map<std::uint64_t, std::string> m_told;  // the last error of each output
    std::unique_ptr<core::midi::Listener> m_midi; // last: its threads stop first
};

} // namespace pxs::apps
