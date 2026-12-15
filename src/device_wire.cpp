// What a value becomes on the wire of each kind of device: an OSC message, DMX channels, MIDI bytes.
#include <pxs/core/device/device.h>
#include <pxs/core/dmx/frame.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace pxs::core::device {

namespace {

double finite(double v, double def) { return std::isfinite(v) ? v : def; }

} // namespace

int nativeMaximum(Kind kind, const Address &address)
{
    if (kind == Kind::Dmx) return address.fine ? 65535 : 255;
    if (kind == Kind::Midi) {
        if (address.message == midi::Kind::PitchBend || (address.fine && address.message == midi::Kind::ControlChange && address.number <= 31)) return 16383;
        if (address.message != midi::Kind::ProgramChange) return 127;
    }
    return 1;
}

double unit(const Address &a, double value)
{
    if (!std::isfinite(value) || !(a.max > a.min)) return 0.0;
    return std::clamp((value - a.min) / (a.max - a.min), 0.0, 1.0);
}

osc::Message oscMessage(const std::string &path, char type, double value)
{
    osc::Message m; // its arguments start empty: each kind adds its one
    m.address = path;
    if (!std::isfinite(value)) value = 0;
    switch (type) {
    case 'T': m.types = value >= 0.5 ? "T" : "F"; m.args.emplace_back(value >= 0.5); break;
    case 'i': {
        const double r = std::clamp(std::round(value), double(std::numeric_limits<std::int32_t>::min()), double(std::numeric_limits<std::int32_t>::max()));
        m.types = "i";
        m.args.emplace_back(std::int32_t(r));
        break;
    }
    case 'h': {
        const double r = std::clamp(std::round(value), -9.2e18, 9.2e18);
        m.types = "h";
        m.args.emplace_back(std::int64_t(r));
        break;
    }
    case 'd': m.types = "d"; m.args.emplace_back(value); break;
    default: m.types = "f"; m.args.emplace_back(float(value)); break;
    }
    return m;
}

osc::Message oscMessage(const Address &a, double value)
{
    // A switch is on from the middle of its range
    if (a.type == 'T') return oscMessage(a.path, 'T', unit(a, value) >= 0.5 ? 1.0 : 0.0);
    return oscMessage(a.path, a.type, value);
}

std::pair<int, int> dmxChannels(const Device &d, const Patch &p, const Address &a)
{
    if (d.kind != Kind::Dmx) return {0, 0};
    const int width = a.fine ? 2 : 1;
    const long first = long(p.start) + long(a.channel) - 1;
    if (a.channel < 1 || p.start < 1 || first + width - 1 > kChannelCount) return {0, 0};
    return {int(first), width};
}

static void encodeLevel(const Address &a, double value, std::uint8_t *out)
{
    const double level = std::clamp(finite(value, 0), 0.0, double(nativeMaximum(Kind::Dmx, a)));
    const auto v = std::uint16_t(std::lround(level));
    if (a.fine) *out++ = std::uint8_t(v >> 8);
    *out = std::uint8_t(v & 0xff);
}

std::vector<std::uint8_t> dmxBytes(const Address &a, double value)
{
    std::vector<std::uint8_t> bytes(a.fine ? 2u : 1u);
    encodeLevel(a, value, bytes.data());
    return bytes;
}

bool writeDmx(const Device &d, const Patch &p, const Address &a, double value, std::uint8_t *universe, std::size_t size)
{
    const auto [first, width] = dmxChannels(d, p, a);
    if (first == 0 || !universe || std::size_t(first - 1) + std::size_t(width) > size) return false;
    encodeLevel(a, value, universe + (first - 1));
    return true;
}

midi::Bytes midiBytes(const Address &a, double value)
{
    const double u = std::clamp(finite(value, 0), 0.0, double(nativeMaximum(Kind::Midi, a))) / nativeMaximum(Kind::Midi, a);
    switch (a.message) {
    case midi::Kind::ControlChange: {
        if (!a.fine || a.number < 0 || a.number > 31) return midi::controlChange(a.midiChannel, a.number, u);
        const int level = int(std::round(u * 16383));
        auto coarse = midi::controlChange(a.midiChannel, a.number, (level >> 7) / 127.0);
        const auto fine = midi::controlChange(a.midiChannel, a.number + 32, (level & 127) / 127.0);
        coarse.insert(coarse.end(), fine.begin(), fine.end());
        return coarse;
    }
    case midi::Kind::Note: return u > 0 ? midi::noteOn(a.midiChannel, a.number, u) : midi::noteOff(a.midiChannel, a.number);
    case midi::Kind::PitchBend: return midi::pitchBend(a.midiChannel, u);
    case midi::Kind::ProgramChange: return u >= 0.5 ? midi::programChange(a.midiChannel, a.number) : midi::Bytes{};
    }
    return {};
}

} // namespace pxs::core::device
