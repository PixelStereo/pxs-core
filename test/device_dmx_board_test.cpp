// The DMX outputs as endpoints, the levels of the fixtures on them, and a host and a port as they are typed.
#include "check.h"

#include <pxs/core/device/dmx_board.h>

#include <limits>

using namespace pxs::core;
using namespace pxs::core::device;

namespace {

dmx::Output output(std::uint64_t id, const std::string &name)
{
    dmx::Output o;
    o.id = id;
    o.name = name;
    return o;
}

std::uint64_t fixture(Registry &registry, std::uint64_t onOutput, int universe, int start)
{
    Device d;
    d.kind = Kind::Dmx;
    d.name = "Spot";
    device::Address dimmer, pan;
    dimmer.path = "/dimmer";
    dimmer.channel = 1;
    pan.path = "/pan";
    pan.channel = 2;
    pan.fine = true;
    d.addresses = {dimmer, pan};
    d.patches = {Patch{dmxEndpointOf(onOutput), Direction::Out, universe, start, 1}};
    return registry.put(d);
}

void outputs()
{
    Registry registry;
    DmxBoard board;
    CHECK(outputOf(dmxEndpointOf(7)) == 7 && outputOf(3) == 0);
    auto odd = output(0, "");
    odd.rate = std::numeric_limits<double>::quiet_NaN();
    odd.priority = 900;
    odd.port = -4;
    board.setOutputs({output(4, "Stage"), output(4, "Twice"), odd}, registry);
    CHECK(board.outputs().size() == 3 && board.outputs()[0].id == 4 && board.outputs()[1].id == 5 && board.outputs()[2].id == 6);
    CHECK(board.outputs()[2].rate == dmx::Output{}.rate && board.outputs()[2].priority == 200 && board.outputs()[2].port == 0);
    CHECK(board.endpoints().size() == 3 && board.endpoints().at(dmxEndpointOf(4)).name == "Stage");
    CHECK(board.endpoints().at(dmxEndpointOf(6)).name == "DMX output" && !board.endpoints().at(dmxEndpointOf(6)).manual);
    // The id of an output that is gone, or that a patch still names, is not given to another
    board.setOutputs({}, registry);
    CHECK(board.endpoints().empty() && board.nextOutputId(registry) == 7);
    fixture(registry, 40, 1, 1);
    CHECK(board.nextOutputId(registry) == 41);
}

void levels()
{
    Registry registry;
    DmxBoard board;
    const auto spot = fixture(registry, 7, 2, 101);
    board.setOutputs({output(7, "Stage")}, registry);
    CHECK(board.takeChanged() && !board.takeChanged()); // its universe, at zero
    CHECK(board.level(registry, spot, "/dimmer") == 0 && !board.level(registry, spot, "/none") && !board.level(registry, 99, "/dimmer"));
    CHECK(board.send(spot, "/dimmer", 255) && board.send(spot, "/pan", 32769) && !board.send(spot, "/none", 1));
    CHECK(board.level(registry, spot, "/dimmer") == 255 && board.level(registry, spot, "/pan") == 32769);
    const auto &u = board.universes().at({7, 2});
    CHECK(u.size() == 512 && u[100] == 255 && u[101] == 128 && u[102] == 1 && u[103] == 0);
    CHECK(board.takeChanged());
    CHECK(board.send(spot, "/dimmer", 255) && !board.takeChanged()); // the same
    CHECK(board.value(spot, "/dimmer") == 255.0);
    board.clearLevels();
    CHECK(board.takeChanged() && board.level(registry, spot, "/dimmer") == 0 && !board.value(spot, "/dimmer"));
    // Patched first on an output that is gone: the level is the one of the output that is there
    Device moved = *registry.findDevice(spot);
    moved.patches.insert(moved.patches.begin(), Patch{dmxEndpointOf(99), Direction::Out, 1, 1, 1});
    registry.put(moved);
    board.configure(registry);
    CHECK(board.send(spot, "/dimmer", 9) && board.level(registry, spot, "/dimmer") == 9);
    board.setOutputs({}, registry); // its universe goes with its output
    CHECK(board.takeChanged() && board.universes().empty() && !board.level(registry, spot, "/dimmer"));
}

void hosts()
{
    const auto is = [](const char *typed, const char *host, int port) { return parseHostPort(typed) == HostPort{host, port}; };
    CHECK(is("10.0.0.1:9000", "10.0.0.1", 9000));
    CHECK(is(" desk.local ", "desk.local", 0));
    CHECK(is("9000", "", 9000));
    CHECK(is("desk : 80", "desk", 80));
    CHECK(is("[::1]:9000", "::1", 9000));
    CHECK(is("[fe80::1%en0]", "fe80::1%en0", 0));
    CHECK(is("::1:9000", "::1:9000", 0)); // an address: the port of one needs its brackets
    CHECK(is("", "", 0));
    for (const char *wrong : {"host:", "host:x", "host:0", "host:65536", "[::1", "[::1]9000", "70000", "-5", "99999999999999"}) CHECK(!parseHostPort(wrong));
    CHECK(hostPort("::1", 9000) == "[::1]:9000" && hostPort("desk", 9000) == "desk:9000");
}

} // namespace

// A universe that the protocol of the output does not have never leaves: said when the fixture is patched
static void aUniverseOfTheProtocol()
{
    Registry registry;
    dmx::Output artnet, sacn;
    artnet.id = 1;
    sacn.id = 2;
    sacn.protocol = dmx::Protocol::Sacn;
    DmxBoard board;
    board.setOutputs({artnet, sacn}, registry);
    const auto on = [&board](std::uint64_t output, int universe) {
        Device lamp;
        lamp.kind = Kind::Dmx;
        Patch p;
        p.endpoint = dmxEndpointOf(output);
        p.universe = universe;
        lamp.patches = {p};
        return board.patchProblem(lamp).empty();
    };
    CHECK(on(1, 0) && on(1, 32767) && !on(1, 32768) && !on(1, -1));
    CHECK(!on(2, 0) && on(2, 1) && on(2, 63999) && !on(2, 64000));
    CHECK(on(3, 0)); // its output is not there: offline, not wrong
}

int main()
{
    aUniverseOfTheProtocol();
    outputs();
    levels();
    hosts();
    return pxs_test::finish("device_dmx_board");
}
