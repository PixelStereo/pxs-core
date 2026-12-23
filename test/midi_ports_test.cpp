#include <pxs/core/midi/ports.h>

#include "check.h"

#include <atomic>
#include <chrono>
#include <thread>

using namespace pxs::core::midi;

namespace {

// With no MIDI backend every port fails with a reason and the lists are empty; with one, a machine may have no MIDI system (a
// container has no sequencer): then a port fails with a reason too. What must hold either way is that a failure says why, a
// port that opens is ours (hidden from the lists) until it is released, and nothing crashes.
void withoutAPort()
{
    std::string why;
    Output out;
    if (!out.open("no such port", &why)) CHECK(!why.empty());
    CHECK(!out.connected());
    why.clear();
    Input in;
    if (!in.open("no such port", [](const std::uint8_t *, std::size_t) {}, &why)) CHECK(!why.empty());
    if (!available()) {
        CHECK(outputNames().empty());
        CHECK(inputNames().empty());
        CHECK(!virtualPorts());
        std::string error;
        CHECK(!openInput("", &error));
        CHECK(!error.empty());
    }
    for (const auto &name : outputNames()) CHECK(!isOwnPort(name));
}

void virtualPortIsOursWhileHeld()
{
    const std::string name = "pxs-ports-test";
    std::string why;
    auto first = virtualOutput(name, &why);
    if (!first) {
        CHECK(!why.empty()); // no virtual ports on this system
        return;
    }
    CHECK(isOwnPort(name));
    CHECK(isOwnPort("Client:" + name + " 20:0")); // ALSA's numbers and its client's name
    CHECK(!isOwnPort("Client:" + name + "x 20:0"));
    CHECK_EQ(first->name(), name);
    CHECK(first->connected()); // ours: nobody unplugs it
    for (const auto &listed : outputNames()) CHECK(listed != name);
    CHECK(virtualOutput(name, &why) == first); // one port, shared
    first->send({0xB0, 1, 2});
    first.reset();
    CHECK(!isOwnPort(name)); // it goes with the last who holds it
}

void listenerWithoutPorts()
{
    Listener listener;
    std::atomic<int> got{0};
    listener.setCallback([&](const std::string &, const std::uint8_t *, std::size_t) { ++got; });
    listener.rescan(); // not wanted: nothing
    CHECK(listener.open().empty());
    listener.setWanted(true);
    CHECK(listener.wanted());
    listener.rescan();
    for (const auto &name : listener.open()) CHECK(!name.empty());
    listener.setWanted(false);
    CHECK(listener.open().empty());
}

} // namespace

int main()
{
    withoutAPort();
    virtualPortIsOursWhileHeld();
    listenerWithoutPorts();
    return pxs_test::finish("midi_ports");
}
