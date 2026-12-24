// The MIDI ports of the devices, on a machine of the test's: plugged, unplugged, back; the application's own; what is heard after the end.
#include "check.h"

#include <pxs/core/device/midi_ports.h>

#include <algorithm>
#include <deque>

using namespace pxs::core;
using namespace pxs::core::device;

namespace {

struct Machine : MidiSystem {
    struct Plug {
        bool there = true;
        std::vector<midi::Bytes> sent;
        std::map<int, Heard> listeners;
    };
    struct FakeOut : Out {
        explicit FakeOut(std::shared_ptr<Plug> p) : plug(std::move(p)) {}
        void send(const midi::Bytes &message) override { plug->sent.push_back(message); }
        bool connected() override { return plug->there; }
        std::shared_ptr<Plug> plug;
    };
    struct FakeIn : In {
        FakeIn(std::shared_ptr<Plug> p, std::string n, int t) : plug(std::move(p)), portName(std::move(n)), token(t) {}
        ~FakeIn() override { plug->listeners.erase(token); }
        std::string name() const override { return portName; }
        std::shared_ptr<Plug> plug;
        std::string portName;
        int token;
    };
    std::map<std::string, std::shared_ptr<Plug>> hardware;
    std::map<std::string, std::weak_ptr<Plug>> own;
    int tokens = 0;

    void plug(const std::string &name) { hardware[name] = std::make_shared<Plug>(); }
    void unplug(const std::string &name)
    {
        hardware.at(name)->there = false;
        hardware.erase(name);
    }
    std::shared_ptr<Plug> find(const std::string &name, bool virtualPort)
    {
        if (!virtualPort) return hardware.count(name) ? hardware.at(name) : nullptr;
        auto port = own[name].lock();
        if (!port) own[name] = port = std::make_shared<Plug>();
        return port;
    }
    bool available() const override { return true; }
    std::vector<std::string> inputNames() const override
    {
        std::vector<std::string> names;
        for (const auto &entry : hardware) names.push_back(entry.first);
        return names;
    }
    std::unique_ptr<Out> output(const std::string &name, bool virtualPort, std::string *error) override
    {
        if (auto port = find(name, virtualPort)) return std::make_unique<FakeOut>(port);
        if (error) *error = "No port " + name;
        return nullptr;
    }
    std::unique_ptr<In> input(const std::string &name, bool virtualPort, Heard heard, std::string *) override
    {
        const auto port = find(name, virtualPort);
        if (!port) return nullptr;
        ++tokens;
        if (heard) port->listeners[tokens] = std::move(heard);
        return std::make_unique<FakeIn>(port, name, tokens);
    }
};

struct Fixture {
    std::shared_ptr<Machine> machine = std::make_shared<Machine>();
    std::deque<std::function<void()>> posted;
    MidiPorts ports{[this](std::function<void()> task) {
                        posted.push_back(std::move(task));
                        return true;
                    },
                    machine};
    std::vector<std::pair<std::uint64_t, int>> heard; // endpoint, number
    std::vector<std::uint64_t> closed;
    Fixture()
    {
        ports.received = [this](std::uint64_t endpoint, const midi::Message &m) { heard.emplace_back(endpoint, m.number); };
        ports.closed = [this](std::uint64_t endpoint) { closed.push_back(endpoint); };
    }
    void turn()
    {
        while (!posted.empty()) {
            const auto task = std::move(posted.front());
            posted.pop_front();
            task();
        }
    }
};

Endpoint port(std::uint64_t id, const std::string &name, const std::string &midiPort)
{
    Endpoint e;
    e.id = id;
    e.kind = Kind::Midi;
    e.name = name;
    e.midiPort = midiPort;
    return e;
}

void press(Machine::Plug &plug, std::uint8_t number)
{
    const std::uint8_t message[] = {0xB0, number, 1};
    for (const auto &entry : plug.listeners) entry.second(message, sizeof message);
}

void outputs()
{
    Fixture f;
    const auto desk = port(1, "Desk", "Desk"), same = port(2, "Other", "Desk");
    CHECK(f.ports.open(desk) == "No port Desk" && !f.ports.isOpen(desk) && !f.ports.send(desk, {0xB0, 1, 2}));
    CHECK(!f.ports.look(desk).news); // still not there: nothing to say
    f.machine->plug("Desk");
    const auto found = f.ports.look(desk);
    CHECK(found.news && found.back && found.error.empty() && f.ports.isOpen(same));
    CHECK(f.ports.send(desk, {0xB0, 1, 2}) && f.ports.send(desk, {0xB0, 1, 2, 0xB0, 33, 4}));
    CHECK((f.machine->hardware["Desk"]->sent == std::vector<midi::Bytes>{{0xB0, 1, 2}, {0xB0, 1, 2}, {0xB0, 33, 4}}));
    CHECK(f.ports.send(desk, {0xF0, 1, 2, 3, 4, 0xF7}) && f.machine->hardware["Desk"]->sent.back().size() == 6); // whole
    CHECK(!f.ports.look(desk).news);
    f.machine->unplug("Desk");
    const auto lost = f.ports.look(desk);
    CHECK(lost.news && !lost.back && lost.error == "No port Desk" && !f.ports.isOpen(desk));
    f.machine->plug("Desk");
    CHECK(f.ports.look(desk).back);
    f.ports.keep({&same});
    CHECK(f.ports.isOpen(same)); // another endpoint names the port
    f.ports.keep({});
    CHECK(!f.ports.isOpen(same));
}

void inputs()
{
    Fixture f;
    f.machine->plug("Desk");
    f.machine->plug("Pads");
    const auto desk = port(1, "Desk", "Desk"), pads = port(2, "Pads", "Pads");
    f.ports.listen({desk, pads});
    const auto plug = f.machine->hardware["Desk"];
    press(*plug, 7);
    CHECK(f.heard.empty()); // on the port's thread: said on the owner's
    f.turn();
    CHECK((f.heard == std::vector<std::pair<std::uint64_t, int>>{{1, 7}}));
    // Heard, and no longer listened to when its turn comes
    press(*plug, 8);
    f.ports.listen({pads});
    f.turn();
    CHECK(f.heard.size() == 1 && plug->listeners.empty() && !f.ports.listens(1) && f.ports.listens(2));
    CHECK(f.closed == std::vector<std::uint64_t>{1});
    // The other one goes on when a controller is unplugged, and the one that is back is heard
    f.ports.listen({desk, pads});
    CHECK(!f.ports.dropUnplugged());
    f.machine->unplug("Desk");
    CHECK(f.ports.dropUnplugged() && !f.ports.listens(1) && f.ports.inputs() == 1);
    f.machine->plug("Desk");
    f.ports.listen({desk, pads});
    press(*f.machine->hardware["Desk"], 9);
    f.turn();
    CHECK(f.heard.back() == std::pair(std::uint64_t{1}, 9));
}

void ownPorts()
{
    Fixture f;
    auto show = port(1, "Show Midi", kVirtualMidiPort);
    CHECK(f.ports.open(show).empty() && f.ports.isOpen(show));
    CHECK(!f.machine->own["Show Midi In"].expired() && !f.machine->own["Show Midi Out"].expired()); // both, patched or not
    f.ports.listen({show});
    CHECK(!f.ports.dropUnplugged() && !f.ports.look(show).news); // not in the machine's list, and there
    press(*f.machine->own["Show Midi In"].lock(), 5);
    f.turn();
    CHECK(f.heard.size() == 1);
    show.name = "Renamed"; // its ports are named after it
    f.ports.listen({show});
    CHECK(f.ports.open(show).empty());
    f.ports.keep({&show});
    CHECK(f.machine->own["Show Midi In"].expired() && f.machine->own["Show Midi Out"].expired() && !f.machine->own["Renamed In"].expired());
    f.ports.clear();
    CHECK(f.machine->own["Renamed In"].expired() && f.ports.inputs() == 0);
}

} // namespace

int main()
{
    outputs();
    inputs();
    ownPorts();
    return pxs_test::finish("device_midi_ports");
}
