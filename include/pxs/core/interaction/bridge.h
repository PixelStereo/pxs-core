#pragma once
// The interactions of an application whose values are a Tree: what an OSC or a MIDI message is as events (the sources), and the Host that
// reads and writes the tree (the targets). An application with values of its own writes its own Host (runner.h).
#include <pxs/core/interaction/runner.h>
#include <pxs/core/midi/message.h>
#include <pxs/core/osc/codec.h>
#include <pxs/core/tree/model.h>
#include <pxs/core/tree/preset.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace pxs::core::interaction {

// An OSC message: one event per argument that is a number or a switch, and one for a whole colour (an 'r', or three or four floats). A
// message with no argument is an impulse: 1, then 0. At most kMaxOscArguments arguments
std::vector<Event> eventsOf(const osc::Message &message);
// A MIDI message heard on that port. A program change is an impulse: 1, then 0
std::vector<Event> eventsOf(const midi::Message &message, const std::string &port = {});

// An interaction driven by an OSC address, or by a controller (channel 0: any): add its filters, then give it a target
Interaction fromOsc(const std::string &address, int argument = 0);
Interaction fromController(int controller, int channel = 0);

// Holder 0 is the tree; there is no other. An address holds one argument (a colour or a point is one node per component: "/tint/r",
// "/position/x"). A locked node is not written, and a fade running on an address an interaction writes lets it go.
class TreeHost : public Host {
public:
    explicit TreeHost(tree::Tree &tree, tree::PresetPlayback *playback = nullptr) : m_tree(tree), m_playback(playback) {}
    bool info(std::uint64_t holder, const std::string &path, Info *out) const override;
    bool read(std::uint64_t holder, const std::string &path, double *value) const override;
    bool write(std::uint64_t holder, const std::string &path, const Value &value) override;
    void sendOsc(const Consequence &c, double sourceValue) override;

    // An Action that sends OSC to "host:port": the message, its "$value" arguments replaced by the source's value
    std::function<void(const std::string &destination, const osc::Message &message)> onSend;

private:
    tree::Tree &m_tree;
    tree::PresetPlayback *m_playback;
};

} // namespace pxs::core::interaction
