// What comes in to the devices patched IN, without a socket: which address a message is for, and its value there.
#include "check.h"

#include <pxs/core/device/inputs.h>

#include <limits>
#include <utility>

using namespace pxs::core;
using namespace pxs::core::device;

namespace {

struct Said {
    std::uint64_t device;
    std::string path;
    double value;
    bool operator==(const Said &) const = default;
};

struct Fixture {
    Registry registry;
    Inputs inputs{registry};
    std::vector<Said> said;
    Fixture()
    {
        inputs.received = [this](std::uint64_t device, const std::string &path, double value) { said.push_back({device, path, value}); };
    }
    std::uint64_t endpoint(Kind kind, std::uint16_t port = 0, const std::string &midiPort = {})
    {
        Endpoint e;
        e.kind = kind;
        e.name = "e";
        e.host = "127.0.0.1";
        e.port = port;
        e.midiPort = midiPort;
        return registry.put(e);
    }
    std::uint64_t device(Kind kind, const std::string &name, std::vector<Address> addresses, std::vector<Patch> patches)
    {
        Device d;
        d.kind = kind;
        d.name = name;
        d.addresses = std::move(addresses);
        d.patches = std::move(patches);
        return registry.put(d);
    }
    std::vector<Said> take() { return std::exchange(said, {}); }
};

Patch in(std::uint64_t endpoint, int universe = 1, int start = 1) { return {endpoint, Direction::In, universe, start, 1}; }
Patch out(std::uint64_t endpoint) { return {endpoint, Direction::Out, 1, 1, 1}; }

Address control(const std::string &path, int channel, int number, bool fine = false)
{
    Address a;
    a.path = path;
    a.message = midi::Kind::ControlChange;
    a.midiChannel = channel;
    a.number = number;
    a.fine = fine;
    return a;
}

midi::Message cc(int channel, int number, int value) { return {midi::Kind::ControlChange, channel, number, value / 127.0}; }

void oscInputs()
{
    Fixture f;
    const auto a = f.endpoint(Kind::Osc, 9000), b = f.endpoint(Kind::Osc, 9001);
    Address level;
    level.path = "/level";
    const auto declared = f.device(Kind::Osc, "Declared", {level}, {in(a)});
    const auto open = f.device(Kind::Osc, "Open", {}, {in(a)});
    f.device(Kind::Osc, "Sent to", {level}, {out(a)});
    f.device(Kind::Osc, "Elsewhere", {level}, {in(b)});

    f.inputs.receiveOsc(9000, {"/level", "f", {0.5f}});
    CHECK((f.take() == std::vector<Said>{{declared, "/level", 0.5}, {open, "/level", 0.5}}));
    f.inputs.receiveOsc(9000, {"/other", "T", {true}});
    CHECK((f.take() == std::vector<Said>{{open, "/other", 1}}));
    CHECK(f.inputs.value(open, "/other") && *f.inputs.value(open, "/other") == 1 && !f.inputs.value(declared, "/other"));
    // Not a number, nothing, not finite
    f.inputs.receiveOsc(9000, {"/level", "s", {std::string("1")}});
    f.inputs.receiveOsc(9000, {"/level", "", {}});
    f.inputs.receiveOsc(9000, {"/level", "f", {std::numeric_limits<float>::quiet_NaN()}});
    CHECK(f.take().empty());

    // A device that declares nothing takes so many addresses, and goes on hearing those
    for (std::size_t i = 0; i < Inputs::kMaxOpenAddresses + 10; ++i) f.inputs.receiveOsc(9000, {"/n" + std::to_string(i), "i", {std::int32_t(1)}});
    CHECK_EQ(f.take().size(), Inputs::kMaxOpenAddresses - 2); // /level and /other were there
    f.inputs.receiveOsc(9000, {"/other", "d", {2.0}});
    CHECK_EQ(f.take().size(), std::size_t(1));
    f.inputs.forget(open);
    CHECK(!f.inputs.value(open, "/other") && f.inputs.value(declared, "/level"));
    f.inputs.clear();
    CHECK(!f.inputs.value(declared, "/level"));
}

void midiInputs()
{
    Fixture f;
    const auto port = f.endpoint(Kind::Midi, 0, "One"), other = f.endpoint(Kind::Midi, 0, "Two");
    const auto id = f.device(Kind::Midi, "Desk", {control("/fader", 1, 7), control("/fine", 2, 1, true)}, {in(port)});

    f.inputs.receiveMidi(port, cc(1, 7, 100));
    CHECK((f.take() == std::vector<Said>{{id, "/fader", 100}}));
    f.inputs.receiveMidi(port, cc(2, 7, 100)); // another channel
    f.inputs.receiveMidi(other, cc(1, 7, 100)); // another port
    CHECK(f.take().empty());
    f.inputs.receiveMidi(port, cc(2, 1, 64));
    f.inputs.receiveMidi(port, cc(2, 33, 5));
    CHECK((f.take() == std::vector<Said>{{id, "/fine", 64 << 7}, {id, "/fine", (64 << 7) | 5}}));
    f.inputs.portClosed(port); // the coarse half is not that of the port that comes back
    f.inputs.receiveMidi(port, cc(2, 33, 5));
    CHECK((f.take() == std::vector<Said>{{id, "/fine", 5}}));
    f.inputs.receiveMidi(port, cc(0, 7, 1)); // no such channel, no such control
    f.inputs.receiveMidi(port, cc(17, 7, 1));
    f.inputs.receiveMidi(port, cc(1, -1, 1));
    CHECK(f.take().empty());
}

void dmxInputs()
{
    Fixture f;
    constexpr std::uint64_t output = 1000; // a DMX output is the application's: not in the registry
    Address dimmer, pan;
    dimmer.path = "/dimmer";
    dimmer.channel = 1;
    pan.path = "/pan";
    pan.channel = 2;
    pan.fine = true;
    const auto id = f.device(Kind::Dmx, "Spot", {dimmer, pan}, {in(output, 3, 10)});
    std::vector<std::uint8_t> levels(512, 0);
    levels[9] = 200;
    levels[10] = 1;
    levels[11] = 2;
    const auto yes = [](const Patch &p) { return p.endpoint == output; };

    f.inputs.receiveDmx(2, levels.data(), levels.size(), yes);                              // another universe
    f.inputs.receiveDmx(3, levels.data(), levels.size(), [](const Patch &) { return false; }); // not where it listens
    CHECK(f.take().empty());
    f.inputs.receiveDmx(3, levels.data(), levels.size(), yes);
    CHECK((f.take() == std::vector<Said>{{id, "/dimmer", 200}, {id, "/pan", 258}}));
    f.inputs.receiveDmx(3, levels.data(), levels.size(), yes); // the same again
    CHECK(f.take().empty());
    levels[9] = 201;
    f.inputs.receiveDmx(3, levels.data(), 11, yes); // a short frame: the pan's second byte is not there
    CHECK((f.take() == std::vector<Said>{{id, "/dimmer", 201}}));
}

// What hears a value may remove the devices the same message was for
void changedMeanwhile()
{
    Fixture f;
    const auto port = f.endpoint(Kind::Osc, 9000);
    const auto first = f.device(Kind::Osc, "A", {}, {in(port)}), second = f.device(Kind::Osc, "B", {}, {in(port)});
    int heard = 0;
    f.inputs.received = [&](std::uint64_t id, const std::string &, double) {
        ++heard;
        const auto gone = id == first ? second : first;
        f.registry.remove(gone);
        f.inputs.forget(gone);
    };
    f.inputs.receiveOsc(9000, {"/x", "i", {std::int32_t(1)}});
    CHECK_EQ(heard, 1);
}

} // namespace

int main()
{
    oscInputs();
    midiInputs();
    dmxInputs();
    changedMeanwhile();
    return pxs_test::finish("device_inputs");
}
