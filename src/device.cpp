#include <pxs/core/device/device.h>

#include <algorithm>
#include <charconv>
#include <set>
#include <string>
#include <string_view>
#include <tuple>

namespace pxs::core::device {

namespace {

struct KindInfo {
    const char *key, *name;
};
const KindInfo kKinds[kKindCount] = {{"oscquery", "OSCQuery"}, {"osc", "OSC"}, {"dmx", "DMX"}, {"midi", "MIDI"},
                                     {"timecode", "Timecode"}, {"audio", "Audio"}};
const KindInfo &info(Kind k) { return kKinds[std::clamp(int(k), 0, kKindCount - 1)]; }

} // namespace

const char *key(Kind k) { return info(k).key; }
const char *name(Kind k) { return info(k).name; }

std::optional<Kind> kindFromKey(std::string_view key)
{
    for (int i = 0; i < kKindCount; ++i)
        if (key == kKinds[i].key) return Kind(i);
    return std::nullopt;
}

const char *key(Direction d) { return d == Direction::In ? "in" : "out"; }

std::optional<Direction> directionFromKey(std::string_view key)
{
    if (key == "in") return Direction::In;
    if (key == "out") return Direction::Out;
    return std::nullopt;
}

bool Address::operator==(const Address &o) const
{
    return std::tie(path, min, max, type, channel, fine, midiChannel, message, number)
        == std::tie(o.path, o.min, o.max, o.type, o.channel, o.fine, o.midiChannel, o.message, o.number);
}

std::optional<Device> defaultDevice(Kind kind)
{
    Device d;
    d.kind = kind;
    Address a;
    switch (kind) {
    case Kind::Osc:
        d.name = "OSC device";
        a.path = "/value";
        break;
    case Kind::Dmx:
        d.name = "DMX fixture";
        a.path = "/dimmer";
        break;
    case Kind::Midi:
        d.name = "MIDI device";
        a.path = "/cc/1";
        a.number = 1;
        break;
    case Kind::Timecode:
        d.name = "Timecode";
        return d; // a time, not parameters: no address
    case Kind::OscQuery:
    case Kind::Audio: return std::nullopt;
    }
    d.addresses.push_back(std::move(a));
    return d;
}

bool allowed(Kind device, Kind endpoint, Direction direction)
{
    switch (device) {
    case Kind::OscQuery: return endpoint == Kind::OscQuery && direction == Direction::Out;
    case Kind::Osc: return endpoint == Kind::Osc;
    case Kind::Dmx: return endpoint == Kind::Dmx;
    case Kind::Midi: return endpoint == Kind::Midi;
    case Kind::Timecode: // MTC, LTC; in: read, out: written. Art-Net's is read only
        return endpoint == Kind::Midi || endpoint == Kind::Audio || (endpoint == Kind::Dmx && direction == Direction::In);
    case Kind::Audio: return false;
    }
    return false;
}

std::optional<Endpoint> defaultEndpoint(Kind kind)
{
    Endpoint e;
    e.kind = kind;
    switch (kind) {
    case Kind::Osc:
        e.name = "OSC";
        e.host = "127.0.0.1";
        e.port = 9001;
        return e;
    case Kind::Midi:
        e.name = "MIDI";
        return e;
    case Kind::Audio:
        e.name = "Audio";
        e.audioDevice = "@default";
        return e;
    case Kind::Dmx:
        e.name = "DMX output";
        return e;
    case Kind::OscQuery:  // found on the network, or added by its host and port
    case Kind::Timecode:  // a device, not a transport
        return std::nullopt;
    }
    return std::nullopt;
}

const Address *Device::address(std::string_view path) const
{
    for (const Address &a : addresses)
        if (a.path == path) return &a;
    return nullptr;
}

ParameterNode parameterTree(const std::vector<std::string> &paths)
{
    ParameterNode root;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        const std::string_view path = paths[i];
        if (path.empty()) continue;
        auto *node = &root;
        std::size_t start = path.front() == '/' ? 1 : 0;
        while (path != "/") {
            const auto end = path.find('/', start);
            node = &node->children[std::string(path.substr(start, end - start))];
            if (end == std::string_view::npos) break;
            start = end + 1;
        }
        node->parameter = i;
    }
    return root;
}

std::string namespaceSegment(std::string_view name)
{
    std::string segment;
    bool separator = false;
    for (char c : name) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || static_cast<unsigned char>(c) >= 128) {
            if (separator && !segment.empty()) segment += '-';
            segment += c;
            separator = false;
        } else separator = true;
    }
    if (segment.empty()) return "device";
    if (segment.find_first_not_of("0123456789") == std::string::npos) return "device-" + segment;
    return segment;
}

std::string Device::key() const
{
    std::string k = std::string(device::key(kind)) + ":";
    return k + name;
}

std::string Device::validate() const
{
    std::set<std::string> seen;
    for (const Address &a : addresses) {
        if (a.path.empty() || a.path[0] != '/') return "An address does not start with /: " + a.path;
        if (!seen.insert(a.path).second) return "The address " + a.path + " is there twice";
        if (kind == Kind::Dmx && (a.channel < 1 || a.channel > kChannelCount)) return "The circuit " + a.path + " is not within channels 1 to 512";
        if (kind == Kind::Midi && (a.midiChannel < 1 || a.midiChannel > 16)) return "The MIDI channel of " + a.path + " is not within 1 to 16";
        if (kind == Kind::Midi && (a.number < 0 || a.number > 127)) return "The MIDI number of " + a.path + " is not within 0 to 127";
        if (kind == Kind::Midi && a.fine && (a.message != midi::Kind::ControlChange || a.number > 31))
            return "A 14-bit MIDI control must use a CC number from 0 to 31: " + a.path;
    }
    for (const Patch &p : patches) {
        if (kind != Kind::Dmx) continue;
        if (p.universe < 1 || p.universe > kMaxUniverse) return "The universe is not within 1 to " + std::to_string(kMaxUniverse);
        if (p.start < 1 || p.start > kChannelCount) return "The start address is not within 1 to 512";
        for (const Address &a : addresses)
            if (dmxChannels(*this, p, a).first == 0) return "The circuit " + a.path + " does not fit in the universe from channel " + std::to_string(p.start);
    }
    return {};
}

int Device::footprint() const
{
    if (kind != Kind::Dmx) return 0;
    int highest = 0;
    for (const Address &a : addresses) highest = std::max(highest, a.channel + (a.fine ? 1 : 0));
    return highest;
}

bool Device::operator==(const Device &o) const
{
    return id == o.id && kind == o.kind && name == o.name && manual == o.manual && addresses == o.addresses && patches == o.patches;
}

std::string hostPort(const std::string &host, int port)
{
    const bool v6 = host.find(':') != std::string::npos;
    return (v6 ? "[" + host + "]" : host) + ":" + std::to_string(port);
}

std::optional<HostPort> parseHostPort(const std::string &typed)
{
    const auto trimmed = [](std::string_view s) {
        constexpr std::string_view blanks = " \t\r\n";
        const auto first = s.find_first_not_of(blanks);
        return first == s.npos ? std::string_view{} : s.substr(first, s.find_last_not_of(blanks) - first + 1);
    };
    const auto number = [&](std::string_view s) -> std::optional<int> {
        s = trimmed(s);
        int n = 0;
        const auto read = std::from_chars(s.data(), s.data() + s.size(), n);
        if (read.ec != std::errc{} || read.ptr != s.data() + s.size()) return std::nullopt;
        return n;
    };
    const std::string_view s = trimmed(typed);
    std::string_view host, port;
    const auto colons = std::count(s.begin(), s.end(), ':');
    const bool portAlone = !s.empty() && s.find_first_not_of("+-0123456789") == s.npos;
    if (!s.empty() && s.front() == '[') {
        const auto end = s.find(']');
        if (end == s.npos) return std::nullopt;
        host = s.substr(1, end - 1);
        port = s.substr(end + 1);
        if (port.empty()) return HostPort{std::string(trimmed(host)), 0};
        if (port.front() != ':') return std::nullopt;
        port.remove_prefix(1);
    } else if (colons > 1 || (!colons && !portAlone)) { // an IPv6 address without brackets has no port: which colon would it be?
        return HostPort{std::string(s), 0};
    } else {
        const auto colon = s.find(':');
        if (colons) host = s.substr(0, colon);
        port = colons ? s.substr(colon + 1) : s;
    }
    const auto value = number(port);
    if (!value || *value < 1 || *value > 65535) return std::nullopt;
    return HostPort{std::string(trimmed(host)), *value};
}

bool Endpoint::isVirtual() const { return kind == Kind::Midi && midiPort == kVirtualMidiPort; }

std::string virtualPortName(const Endpoint &e, Direction d)
{
    if (!e.isVirtual()) return {};
    return e.name + (d == Direction::In ? " In" : " Out");
}

std::string Endpoint::key() const
{
    const std::string prefix = std::string(device::key(kind)) + ":";
    if (kind == Kind::Osc || kind == Kind::OscQuery)
        return prefix + (kind == Kind::OscQuery && !manual ? name : host + ":" + std::to_string(port));
    // A virtual port is its name (two of them are two endpoints)
    if (isVirtual()) return prefix + kVirtualMidiPort + ":" + name;
    // A MIDI port is its name; one not chosen yet is told apart by its name (two of them are two endpoints)
    if (kind == Kind::Midi) return prefix + (midiPort.empty() ? name : midiPort);
    if (kind == Kind::Audio) return prefix + audioDevice;
    return prefix + name;
}

std::string Endpoint::validate() const
{
    if (kind == Kind::Timecode) return "A timecode is a device, not an endpoint";
    if (kind == Kind::Osc || kind == Kind::OscQuery) {
        if (host.empty()) return "No host";
        if (port == 0) return "No port";
    }
    if (kind == Kind::Audio && audioDevice.empty()) return "No audio device";
    if (isVirtual() && name.empty()) return "A virtual MIDI port needs a name: others see it by its name";
    return {};
}

bool Endpoint::operator==(const Endpoint &o) const
{
    return id == o.id && kind == o.kind && name == o.name && manual == o.manual && host == o.host && port == o.port
        && midiPort == o.midiPort && audioDevice == o.audioDevice;
}

} // namespace pxs::core::device
