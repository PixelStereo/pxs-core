#include <pxs/core/midi/ports.h>

#include "check.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#if __has_include(<RtMidi.h>)
#include <RtMidi.h>
#endif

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

// Two controllers of one model have one name on macOS: each is listed, and each of their messages is heard once
void twoPortsOfOneName()
{
#if __has_include(<RtMidi.h>)
    if (!available() || !virtualPorts()) return;
    try {
        RtMidiOut first(RtMidi::UNSPECIFIED, "other"), second(RtMidi::UNSPECIFIED, "other"); // another application's
        first.openVirtualPort("pxs-twin");
        second.openVirtualPort("pxs-twin");
        const auto wait = [](const auto &done) {
            for (int i = 0; i < 200 && !done(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            return done();
        };
        const auto twins = [] {
            std::vector<std::string> out;
            for (const std::string &name : inputNames())
                if (name.find("pxs-twin") != std::string::npos) out.push_back(name);
            return out;
        };
        if (!wait([&] { return twins().size() == 2; })) return; // no MIDI service on this machine
        CHECK(twins()[0] != twins()[1]);
        std::atomic<int> heard[2] = {0, 0};
        Listener listener;
        listener.setCallback([&](const std::string &, const std::uint8_t *message, std::size_t size) {
            if (size == 3 && message[0] == 0x90 && message[1] < 2) ++heard[message[1]];
        });
        listener.setWanted(true);
        const std::vector<unsigned char> one{0x90, 0, 100}, two{0x90, 1, 100};
        first.sendMessage(&one);
        second.sendMessage(&two);
        wait([&] { return heard[0] > 0 && heard[1] > 0; });
        std::this_thread::sleep_for(std::chrono::milliseconds(50)); // one too many would come now
        CHECK_EQ(heard[0].load(), 1);
        CHECK_EQ(heard[1].load(), 1);
    } catch (const RtMidiError &) { // no MIDI system here
    }
#endif
}

// Two controllers of one model, one is unplugged: the one that is gone does not pass for connected
void oneOfTwoAlikeGoes()
{
#if __has_include(<RtMidi.h>)
    if (!available() || !virtualPorts()) return;
    try {
        const auto listed = [] {
            std::vector<std::string> out;
            for (const std::string &name : outputNames())
                if (name.find("pxs-pair") != std::string::npos) out.push_back(name);
            return out;
        };
        const auto wait = [&](std::size_t n) {
            for (int i = 0; i < 200 && listed().size() != n; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            return listed().size() == n;
        };
        RtMidiIn stays(RtMidi::UNSPECIFIED, "other"); // another application's
        stays.openVirtualPort("pxs-pair");
        auto goes = std::make_unique<RtMidiIn>(RtMidi::UNSPECIFIED, "other");
        goes->openVirtualPort("pxs-pair");
        if (!wait(2)) return; // no MIDI service on this machine
        const std::vector<std::string> names = listed();
        std::string why;
        Output first, second;
        CHECK(first.open(names[0], &why));
        CHECK(second.open(names[1], &why));
        CHECK(first.connected());
        CHECK(second.connected());
        goes.reset();
        CHECK(wait(1));
        CHECK(!second.connected());
        CHECK(!first.connected()); // nothing says which: opened again, it is the one left
        CHECK(first.open(listed()[0], &why));
        CHECK(first.connected());
#ifdef __APPLE__ // elsewhere the two have not one name
        CHECK(!second.open(names[1], &why));
        CHECK(!why.empty());
#endif
    } catch (const RtMidiError &) { // no MIDI system here
    }
#endif
}

// A controller plugged in while another plays: nothing of the other is lost
void oneThatStaysIsHeard()
{
#if __has_include(<RtMidi.h>)
    if (!available() || !virtualPorts()) return;
    try {
        RtMidiOut plays(RtMidi::UNSPECIFIED, "other"), comes(RtMidi::UNSPECIFIED, "other");
        plays.openVirtualPort("pxs-plays");
        const auto listed = [](const std::string &part) {
            for (int i = 0; i < 200; ++i, std::this_thread::sleep_for(std::chrono::milliseconds(10)))
                for (const std::string &name : inputNames())
                    if (name.find(part) != std::string::npos) return true;
            return false;
        };
        if (!listed("pxs-plays")) return; // no MIDI service on this machine
        std::atomic<int> heard{0};
        Listener listener;
        listener.setCallback([&](const std::string &port, const std::uint8_t *, std::size_t) {
            if (port.find("pxs-plays") != std::string::npos) ++heard;
        });
        listener.setWanted(true);
        std::atomic<bool> playing{true};
        int sent = 0;
        std::thread hand([&] {
            for (const std::vector<unsigned char> note{0x90, 0, 100}; playing; ++sent) {
                plays.sendMessage(&note);
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
        });
        comes.openVirtualPort("pxs-comes");
        const bool came = listed("pxs-comes");
        listener.rescan();
        playing = false;
        hand.join();
        for (int i = 0; i < 100 && heard < sent; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK(came);
        CHECK_EQ(heard.load(), sent);
        bool both = false;
        for (const std::string &name : listener.open()) both = both || name.find("pxs-comes") != std::string::npos;
        CHECK(both);
    } catch (const RtMidiError &) { // no MIDI system here
    }
#endif
}

} // namespace

int main()
{
    withoutAPort();
    virtualPortIsOursWhileHeld();
    listenerWithoutPorts();
    twoPortsOfOneName();
    oneOfTwoAlikeGoes();
    oneThatStaysIsHeard();
    return pxs_test::finish("midi_ports");
}
