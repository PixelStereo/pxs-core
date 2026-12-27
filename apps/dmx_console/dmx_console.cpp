#include "dmx_console/dmx_console.h"

#include <pxs/core/app/file.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <set>

namespace pxs::apps {

namespace device = core::device;
namespace dmx = core::dmx;
using Json = nlohmann::json;

namespace {

// The registry keeps one device, one endpoint, for a name of a kind: a second one of that name is another
template <class List> std::string freeName(const List &list, const std::string &name)
{
    std::string free = name;
    for (int n = 2; std::any_of(list.begin(), list.end(), [&](const auto *one) { return one->name == free; }); ++n)
        free = name + " " + std::to_string(n);
    return free;
}

constexpr int kRescanMs = 3000; // a controller plugged in is heard

bool isDimmer(const std::string &address)
{
    const std::string last = address.substr(address.rfind('/') + 1);
    return last == "dimmer" || last == "intensity";
}

} // namespace

std::uint64_t DmxConsole::Patch::addOutput(dmx::Output output)
{
    device::Endpoint endpoint;
    endpoint.kind = device::Kind::Dmx;
    endpoint.name = output.name = freeName(registry.endpoints(), output.name);
    output.id = registry.put(endpoint);
    outputs.push_back(output);
    return output.id;
}

std::uint64_t DmxConsole::Patch::addFixture(const std::string &name, std::uint64_t output, int universe, int start,
                                            const std::vector<std::string> &circuits)
{
    device::Device fixture;
    fixture.kind = device::Kind::Dmx;
    fixture.name = freeName(registry.devices(), name);
    int channel = 1;
    for (const std::string &circuit : circuits) {
        device::Address a;
        a.fine = circuit.ends_with(":16");
        a.path = "/" + (a.fine ? circuit.substr(0, circuit.size() - 3) : circuit);
        a.channel = channel;
        channel += a.fine ? 2 : 1;
        fixture.addresses.push_back(std::move(a));
    }
    device::Patch where;
    where.endpoint = output;
    where.universe = universe;
    where.start = start;
    fixture.patches = {where};
    return registry.put(std::move(fixture));
}

std::string DmxConsole::Patch::problem(const device::Device &fixture) const
{
    if (auto why = fixture.validate(); !why.empty()) return why;
    if (auto why = registry.patchProblem(fixture); !why.empty()) return why;
    for (const auto &where : fixture.patches)
        for (const auto &output : outputs)
            if (output.id == where.endpoint)
                if (auto why = output.universeProblem(where.universe); !why.empty()) return why;
    return {};
}

DmxConsole::DmxConsole(const std::string &name, const core::app::Options &options, Patch patch)
    : m_app(name, options), m_patch(std::move(patch)), m_sender(m_app.loop())
{
    std::set<std::uint64_t> outputs;
    for (const auto &output : m_patch.outputs) outputs.insert(output.id);
    m_state.configure(m_patch.registry, outputs);

    std::set<std::string> names;
    for (const device::Device *fixture : m_patch.registry.devices()) {
        if (fixture->kind != device::Kind::Dmx) continue;
        const std::string base = "/" + device::namespaceSegment(fixture->name);
        std::string at = base;
        for (int n = 2; !names.insert(at).second; ++n) at = base + "-" + std::to_string(n); // "Front L" and "front-l"
        const bool dimmed =
            std::any_of(fixture->addresses.begin(), fixture->addresses.end(), [](const auto &a) { return isDimmer(a.path); });
        for (const device::Address &a : fixture->addresses) {
            auto &level = m_app.number(at + a.path, 0, 0, 1);
            level.onChange([this](double) { touched(); });
            m_circuits.push_back(
                {fixture->id, a.path, &level, double(device::nativeMaximum(device::Kind::Dmx, a)), !dimmed || isDimmer(a.path)});
            m_paths.push_back(level.path());
        }
    }
    m_master = &m_app.number("/master", 1, 0, 1).onChange([this](double) { touched(); });
    m_blackout = &m_app.toggle("/blackout", false).onChange([this](bool) { touched(); });
    m_fade = &m_app.number("/preset/fade", 0, 0, 60);
    // The levels alone: a preset does not move the master, nor bring the light back
    m_app.tree().addAction("/preset/store", "s", [this](const core::ValueList &v) {
        return !v.empty() && !m_paths.empty() && m_app.store(v[0].text(), m_paths);
    });
    m_app.tree().addAction("/preset/recall", "s",
                           [this](const core::ValueList &v) { return !v.empty() && m_app.recall(v[0].text(), *m_fade); });

    m_sender.stateChanged = [this](std::uint64_t id) {
        const std::string error = m_sender.state(id).error;
        if (error.empty() || !sendingFailed || m_told[id] == error) return;
        m_told[id] = error;
        const auto *endpoint = m_patch.registry.findEndpoint(id);
        sendingFailed(endpoint ? endpoint->name : std::string(), error);
    };
    m_sender.setOutputs(m_patch.outputs);
    send();
}

DmxConsole::~DmxConsole()
{
    m_app.loop().cancel(m_pending);
}

std::vector<std::string> DmxConsole::problems() const
{
    std::vector<std::string> out;
    for (const auto *fixture : m_patch.registry.devices())
        if (const auto why = m_patch.problem(*fixture); !why.empty()) out.push_back(fixture->name + ": " + why);
    return out;
}

void DmxConsole::touched()
{
    if (!m_pending) m_pending = m_app.loop().after(0, [this] { send(); });
}

dmx::Universes DmxConsole::universes()
{
    const double master = m_blackout->value() ? 0 : m_master->value();
    for (const Circuit &c : m_circuits) m_state.send(c.device, c.address, c.value->value() * c.full * (c.light ? master : 1));
    dmx::Universes out;
    for (const auto &[where, frame] : m_state.render()) out.emplace(where, dmx::Bytes(frame.begin(), frame.end()));
    return out;
}

void DmxConsole::send()
{
    m_pending = 0;
    m_sender.submit(universes());
}

void DmxConsole::listenToMidi()
{
    m_midi = std::make_unique<core::midi::Listener>();
    m_midi->setCallback(
        [this](const std::string &port, const std::uint8_t *message, std::size_t size) { m_app.midi(port, message, size); });
    const auto look = [this] {
        m_midi->setWanted(m_app.interactions().wantsMidi());
        m_midi->rescan();
    };
    look();
    m_app.loop().every(kRescanMs, look);
}

std::string DmxConsole::toJson() const
{
    Json outputs = Json::array();
    for (const auto &output : m_patch.outputs) outputs.push_back(Json::parse(dmx::toJson(output)));
    return Json{{"version", 1},
                {"outputs", std::move(outputs)},
                {"patch", Json::parse(m_patch.registry.toJson())},
                {"app", Json::parse(m_app.toJson())}}
        .dump(1, ' ', false, Json::error_handler_t::replace);
}

std::unique_ptr<DmxConsole> DmxConsole::fromJson(std::string_view text, const std::string &name, const core::app::Options &options,
                                                 std::string *error)
{
    const auto refuse = [&](const std::string &why) -> std::unique_ptr<DmxConsole> {
        if (error) *error = why;
        return nullptr;
    };
    if (!core::app::nestedWithin(text)) return refuse("Not a DMX console project");
    const Json json = Json::parse(text, nullptr, false);
    if (!json.is_object() || json.value("version", Json()) != 1 || !json.contains("outputs") || !json["outputs"].is_array() ||
        !json.contains("patch") || !json.contains("app"))
        return refuse("Not a DMX console project");
    Patch patch;
    if (!patch.registry.fromJson(json["patch"].dump())) return refuse("Its patch cannot be read");
    for (const Json &one : json["outputs"]) {
        const auto output = dmx::outputFromJson(one.dump());
        if (!output || !patch.registry.findEndpoint(output->id)) return refuse("An output is not in the patch");
        if (const auto why = output->validate(); !why.empty()) return refuse(output->name + ": " + why);
        patch.outputs.push_back(*output);
    }
    for (const auto *fixture : patch.registry.devices())
        if (auto why = fixture->validate(); !why.empty() || !(why = patch.registry.patchProblem(*fixture)).empty())
            return refuse(fixture->name + ": " + why);
    auto console = std::make_unique<DmxConsole>(name, options, std::move(patch));
    if (!console->app().load(json["app"].dump())) return refuse("Its levels, presets or mappings cannot be read");
    return console;
}

} // namespace pxs::apps
