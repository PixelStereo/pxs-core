#include <pxs/core/device/inputs.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <variant>
#include <vector>

namespace pxs::core::device {

namespace {

bool patchedIn(const Device &device, std::uint64_t endpoint)
{
    return std::any_of(device.patches.begin(), device.patches.end(),
                       [endpoint](const Patch &p) { return p.endpoint == endpoint && p.direction == Direction::In; });
}

// The value of a message: its first argument, when it is a number or a boolean that means something
std::optional<double> number(const osc::Message &message)
{
    if (message.args.empty() || message.types.empty() || std::string_view("TFihfd").find(message.types.front()) == std::string_view::npos)
        return std::nullopt;
    const double value = std::visit(
        [](const auto &arg) -> double {
            if constexpr (std::is_arithmetic_v<std::decay_t<decltype(arg)>>) return double(arg);
            else return 0;
        },
        message.args.front());
    return std::isfinite(value) ? std::optional(value) : std::nullopt;
}

} // namespace

void Inputs::receiveOsc(std::uint16_t port, const osc::Message &message)
{
    const auto value = number(message);
    if (!value) return;
    std::vector<std::uint64_t> targets; // first: `received` may change the devices
    for (const Device *d : m_registry.devices()) {
        if (d->kind != Kind::Osc || (!d->addresses.empty() && !d->address(message.address))) continue;
        if (std::any_of(d->patches.begin(), d->patches.end(), [this, port](const Patch &p) {
                const Endpoint *e = p.direction == Direction::In ? m_registry.findEndpoint(p.endpoint) : nullptr;
                return e && e->kind == Kind::Osc && e->port == port;
            }))
            targets.push_back(d->id);
    }
    for (const auto id : targets) {
        const Device *d = m_registry.findDevice(id);
        if (!d || (d->addresses.empty() && !m_values.count({id, message.address}) && full(id))) continue;
        store(id, message.address, *value);
    }
}

void Inputs::receiveMidi(std::uint64_t endpoint, const midi::Message &message)
{
    if (message.channel < 1 || message.channel > 16) return;
    auto &controls = m_controls[endpoint][std::size_t(message.channel - 1)];
    if (message.kind == midi::Kind::ControlChange && message.number >= 0 && message.number < 64)
        controls[std::size_t(message.number)] = int(std::round(message.value * 127));
    std::vector<std::tuple<std::uint64_t, std::string, double>> updates; // first: `received` may change the devices
    for (const Device *d : m_registry.devices()) {
        if (d->kind != Kind::Midi || !patchedIn(*d, endpoint)) continue;
        for (const Address &a : d->addresses) {
            if (a.midiChannel != message.channel || a.message != message.kind) continue;
            double value;
            if (a.message == midi::Kind::ControlChange && a.fine && a.number >= 0 && a.number < 32) {
                if (message.number != a.number && message.number != a.number + 32) continue;
                value = (controls[std::size_t(a.number)] << 7) | controls[std::size_t(a.number) + 32];
            } else {
                if (a.message != midi::Kind::PitchBend && a.number != message.number) continue;
                value = std::round(message.value * nativeMaximum(Kind::Midi, a));
            }
            updates.emplace_back(d->id, a.path, value);
        }
    }
    for (const auto &[id, path, value] : updates)
        if (const Device *d = m_registry.findDevice(id); d && patchedIn(*d, endpoint)) store(id, path, value);
}

void Inputs::receiveDmx(int universe, const std::uint8_t *levels, std::size_t size, const std::function<bool(const Patch &)> &heard)
{
    std::map<std::pair<std::uint64_t, std::string>, double> updates; // first: `received` may change the devices
    for (const Device *d : m_registry.devices()) {
        if (d->kind != Kind::Dmx) continue;
        for (const Patch &p : d->patches) {
            if (p.direction != Direction::In || p.universe != universe || !heard(p)) continue;
            for (const Address &a : d->addresses) {
                const auto [first, width] = dmxChannels(*d, p, a);
                if (first < 1 || std::size_t(first) - 1 + std::size_t(width) > size) continue;
                const int coarse = levels[first - 1];
                const int level = width == 2 ? (coarse << 8) | levels[first] : coarse;
                const auto before = m_values.find({d->id, a.path});
                if (before == m_values.end() || before->second != level) updates[{d->id, a.path}] = level;
                else updates.erase({d->id, a.path}); // the last patch that has it wins
            }
        }
    }
    for (const auto &[target, level] : updates)
        if (m_registry.findDevice(target.first)) store(target.first, target.second, level);
}

const double *Inputs::value(std::uint64_t device, const std::string &path) const
{
    const auto it = m_values.find({device, path});
    return it == m_values.end() ? nullptr : &it->second;
}

void Inputs::forget(std::uint64_t device)
{
    auto it = m_values.lower_bound({device, {}});
    while (it != m_values.end() && it->first.first == device) it = m_values.erase(it);
}

void Inputs::clear()
{
    m_controls.clear();
    m_values.clear();
}

void Inputs::store(std::uint64_t device, const std::string &path, double value)
{
    m_values[{device, path}] = value;
    if (received) received(device, path, value);
}

bool Inputs::full(std::uint64_t device) const
{
    std::size_t count = 0;
    for (auto it = m_values.lower_bound({device, {}}); it != m_values.end() && it->first.first == device; ++it)
        if (++count == kMaxOpenAddresses) return true;
    return false;
}

} // namespace pxs::core::device
