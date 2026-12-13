#include <pxs/core/device/device.h>
#include <pxs/core/dmx/frame.h>

#include "json_bounded.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <tuple>
#include <type_traits>

namespace pxs::core::device {

namespace {

using Json = nlohmann::json;

struct KindInfo {
    const char *key, *name;
};
const KindInfo kKinds[kKindCount] = {{"oscquery", "OSCQuery"}, {"osc", "OSC"}, {"dmx", "DMX"}, {"midi", "MIDI"},
                                     {"timecode", "Timecode"}, {"audio", "Audio"}};
const KindInfo &info(Kind k) { return kKinds[std::clamp(int(k), 0, kKindCount - 1)]; }

const char *messageKey(midi::Kind k)
{
    switch (k) {
    case midi::Kind::ControlChange: return "cc";
    case midi::Kind::Note: return "note";
    case midi::Kind::PitchBend: return "pitch_bend";
    case midi::Kind::ProgramChange: return "program";
    }
    return "cc";
}

midi::Kind messageFromKey(const std::string &key)
{
    if (key == "note") return midi::Kind::Note;
    if (key == "pitch_bend") return midi::Kind::PitchBend;
    if (key == "program") return midi::Kind::ProgramChange;
    return midi::Kind::ControlChange;
}

bool isOscType(char t) { return t == 'f' || t == 'd' || t == 'i' || t == 'h' || t == 'T'; }

double finite(double v, double def) { return std::isfinite(v) ? v : def; }

// Json members read with a default, whatever their type in the text: a member of another type is the default. A number that does not
// fit the integer asked for (past its range, not finite) is the default too: it is never converted blindly (that is undefined)
template <typename T>
T member(const Json &j, const char *name, T def)
{
    if (!j.is_object()) return def;
    const auto it = j.find(name);
    if (it == j.end()) return def;
    if constexpr (std::is_integral_v<T> && !std::is_same_v<T, bool>) {
        if (it->is_number_unsigned()) {
            const std::uint64_t u = it->get<std::uint64_t>();
            return u <= std::uint64_t(std::numeric_limits<T>::max()) ? T(u) : def;
        }
        if (it->is_number_integer()) {
            const std::int64_t i = it->get<std::int64_t>();
            if constexpr (std::is_signed_v<T>) return i >= std::int64_t(std::numeric_limits<T>::min()) && i <= std::int64_t(std::numeric_limits<T>::max()) ? T(i) : def;
            else return i >= 0 && std::uint64_t(i) <= std::uint64_t(std::numeric_limits<T>::max()) ? T(i) : def;
        }
        if (it->is_number_float()) {
            const double d = std::trunc(it->get<double>()); // 3.7 is 3, as it always was
            // the first value past the range is a power of two, exactly representable (max() itself may not be)
            const double top = std::ldexp(1.0, std::numeric_limits<T>::digits);
            const double bottom = std::is_signed_v<T> ? -top : 0.0;
            return std::isfinite(d) && d >= bottom && d < top ? T(d) : def;
        }
        return def;
    } else {
        try {
            return it->get<T>();
        } catch (const Json::exception &) {
            return def;
        }
    }
}

Json addressJson(const Address &a, Kind kind)
{
    Json j{{"path", a.path}};
    if (kind == Kind::Osc) {
        j["min"] = a.min;
        j["max"] = a.max;
        j["type"] = std::string(1, a.type);
    }
    if (kind == Kind::Dmx) {
        j["channel"] = a.channel;
        j["fine"] = a.fine;
    }
    if (kind == Kind::Midi) {
        j["midi_channel"] = a.midiChannel;
        j["message"] = messageKey(a.message);
        j["number"] = a.number;
        if (a.fine) j["fine"] = true;
    }
    return j;
}

Address addressFrom(const Json &j, Kind kind)
{
    Address a;
    if (!j.is_object()) return a;
    a.path = member<std::string>(j, "path", std::string());
    if (kind == Kind::Osc) {
        a.min = finite(member(j, "min", 0.0), 0.0);
        a.max = finite(member(j, "max", 1.0), 1.0);
    }
    const std::string type = member<std::string>(j, "type", std::string("f"));
    a.type = type.size() == 1 && isOscType(type[0]) ? type[0] : 'f';
    a.channel = member(j, "channel", 1);
    a.fine = member(j, "fine", false);
    a.midiChannel = member(j, "midi_channel", 1);
    a.message = messageFromKey(member<std::string>(j, "message", std::string("cc")));
    a.number = member(j, "number", 0);
    return a;
}

Json patchJson(const Patch &p)
{
    return Json{{"endpoint", p.endpoint}, {"direction", key(p.direction)}, {"universe", p.universe}, {"start", p.start},
                {"channel", p.channel}};
}

Patch patchFrom(const Json &j)
{
    Patch p;
    p.endpoint = member(j, "endpoint", std::uint64_t(0));
    p.direction = directionFromKey(member<std::string>(j, "direction", std::string("out"))).value_or(Direction::Out);
    p.universe = member(j, "universe", 1);
    p.start = member(j, "start", 1);
    p.channel = member(j, "channel", 1);
    return p;
}

Json deviceJson(const Device &d)
{
    Json j{{"id", d.id}, {"kind", key(d.kind)}, {"name", d.name}};
    Json list = Json::array();
    for (const Address &a : d.addresses) list.push_back(addressJson(a, d.kind));
    j["addresses"] = list;
    Json patches = Json::array();
    for (const Patch &p : d.patches) patches.push_back(patchJson(p));
    j["patches"] = patches;
    return j;
}

std::optional<Device> deviceFrom(const Json &j)
{
    if (!j.is_object()) return std::nullopt;
    const auto kind = kindFromKey(member<std::string>(j, "kind", std::string()));
    if (!kind) return std::nullopt;
    Device d;
    d.kind = *kind;
    d.id = member(j, "id", std::uint64_t(0));
    d.name = member<std::string>(j, "name", std::string());
    if (d.kind != Kind::OscQuery) {
        const Json list = j.contains("addresses") ? j.at("addresses") : Json::array();
        if (list.is_array())
            for (const Json &a : list) d.addresses.push_back(addressFrom(a, d.kind));
    }
    const Json patches = j.contains("patches") ? j.at("patches") : Json::array();
    if (patches.is_array())
        for (const Json &p : patches) d.patches.push_back(patchFrom(p));
    return d;
}

Json endpointJson(const Endpoint &e)
{
    return Json{{"id", e.id},
                {"kind", key(e.kind)},
                {"name", e.name},
                {"host", e.host},
                {"port", e.port},
                {"midi_port", e.midiPort},
                {"audio_device", e.audioDevice}};
}

std::optional<Endpoint> endpointFrom(const Json &j)
{
    if (!j.is_object()) return std::nullopt;
    const auto kind = kindFromKey(member<std::string>(j, "kind", std::string()));
    if (!kind) return std::nullopt;
    Endpoint e;
    e.id = member(j, "id", std::uint64_t(0));
    e.kind = *kind;
    e.name = member<std::string>(j, "name", std::string());
    e.host = member<std::string>(j, "host", std::string());
    const int port = member(j, "port", 0);
    e.port = port > 0 && port <= 65535 ? std::uint16_t(port) : 0;
    e.midiPort = member<std::string>(j, "midi_port", std::string());
    e.audioDevice = member<std::string>(j, "audio_device", std::string());
    return e;
}

// A JSON text, read without an exception (a text that is not JSON: null)
Json parse(const std::string &text)
{
    Json j = jsonbound::parseBounded(text);
    return j.is_discarded() ? Json() : j;
}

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
    case Kind::Timecode: return endpoint == Kind::Midi || endpoint == Kind::Audio; // MTC, LTC; in: read, out: written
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

// ---- the wire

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
    osc::Message m;
    m.address = path;
    if (!std::isfinite(value)) value = 0;
    switch (type) {
    case 'T': m.types = value >= 0.5 ? "T" : "F"; m.args = {value >= 0.5}; break;
    case 'i': {
        const double r = std::clamp(std::round(value), double(std::numeric_limits<std::int32_t>::min()), double(std::numeric_limits<std::int32_t>::max()));
        m.types = "i";
        m.args = {std::int32_t(r)};
        break;
    }
    case 'h': {
        const double r = std::clamp(std::round(value), -9.2e18, 9.2e18);
        m.types = "h";
        m.args = {std::int64_t(r)};
        break;
    }
    case 'd': m.types = "d"; m.args = {value}; break;
    default: m.types = "f"; m.args = {float(value)}; break;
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

std::vector<std::uint8_t> dmxBytes(const Address &a, double value)
{
    const double level = std::clamp(finite(value, 0), 0.0, double(nativeMaximum(Kind::Dmx, a)));
    if (!a.fine) return {std::uint8_t(std::lround(level))};
    const auto v = std::uint16_t(std::lround(level));
    return {std::uint8_t(v >> 8), std::uint8_t(v & 0xff)};
}

bool writeDmx(const Device &d, const Patch &p, const Address &a, double value, std::uint8_t *universe, std::size_t size)
{
    const auto [first, width] = dmxChannels(d, p, a);
    if (first == 0 || !universe || std::size_t(first - 1 + width) > size) return false;
    const auto bytes = dmxBytes(a, value);
    std::copy(bytes.begin(), bytes.end(), universe + (first - 1));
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

// ---- saved

std::string toJson(const Device &d) { return deviceJson(d).dump(); }

std::optional<Device> fromJson(const std::string &json)
{
    try {
        return deviceFrom(parse(json));
    } catch (const Json::exception &) { // a member of another type than the one expected
        return std::nullopt;
    }
}

std::string toJson(const Endpoint &e) { return endpointJson(e).dump(); }

std::optional<Endpoint> endpointFromJson(const std::string &json)
{
    try {
        return endpointFrom(parse(json));
    } catch (const Json::exception &) {
        return std::nullopt;
    }
}

// ---- the registry

std::uint64_t Registry::idFor(const std::string &key)
{
    const auto it = m_ids.find(key);
    if (it != m_ids.end()) {
        const std::uint64_t id = it->second;
        const bool held = m_devices.count(id) || m_endpoints.count(id);
        const bool sameKey = (m_devices.count(id) && m_devices.at(id).key() == key) || (m_endpoints.count(id) && m_endpoints.at(id).key() == key);
        if (!held || sameKey) return id;
        m_ids.erase(it); // its id is another device's now: a new one
    }
    for (bool used = true; used;) {
        used = m_devices.count(m_next) > 0 || m_endpoints.count(m_next) > 0;
        for (const auto &[k, id] : m_ids) used = used || id == m_next;
        if (used) ++m_next;
    }
    m_ids[key] = m_next;
    return m_next++;
}

namespace {

// Keeps the key of an id: a renamed (or moved) thing leaves its old key, which a new one may take
void rekey(std::map<std::string, std::uint64_t> &ids, std::uint64_t id, const std::string &key)
{
    for (auto it = ids.begin(); it != ids.end();) it = it->second == id && it->first != key ? ids.erase(it) : std::next(it);
    ids[key] = id;
}

} // namespace

std::uint64_t Registry::put(Device d)
{
    if (d.id == 0) d.id = idFor(d.key());
    else {
        rekey(m_ids, d.id, d.key());
        m_next = std::max(m_next, d.id + 1);
    }
    const std::uint64_t id = d.id;
    m_devices[id] = std::move(d);
    return id;
}

std::uint64_t Registry::put(Endpoint e)
{
    if (e.id == 0) e.id = idFor(e.key());
    else {
        rekey(m_ids, e.id, e.key());
        m_next = std::max(m_next, e.id + 1);
    }
    const std::uint64_t id = e.id;
    m_endpoints[id] = std::move(e);
    return id;
}

bool Registry::remove(std::uint64_t id)
{
    forgetSent(id);
    if (m_endpoints.erase(id) > 0) return true;
    return m_devices.erase(id) > 0;
}

Device *Registry::findDevice(std::uint64_t id)
{
    const auto it = m_devices.find(id);
    return it == m_devices.end() ? nullptr : &it->second;
}

const Device *Registry::findDevice(std::uint64_t id) const
{
    const auto it = m_devices.find(id);
    return it == m_devices.end() ? nullptr : &it->second;
}

Endpoint *Registry::findEndpoint(std::uint64_t id)
{
    const auto it = m_endpoints.find(id);
    return it == m_endpoints.end() ? nullptr : &it->second;
}

const Endpoint *Registry::findEndpoint(std::uint64_t id) const
{
    const auto it = m_endpoints.find(id);
    return it == m_endpoints.end() ? nullptr : &it->second;
}

std::vector<const Device *> Registry::devices() const
{
    std::vector<const Device *> out;
    for (const auto &[id, d] : m_devices) out.push_back(&d);
    std::stable_sort(out.begin(), out.end(), [](const Device *a, const Device *b) { return std::tie(a->kind, a->name) < std::tie(b->kind, b->name); });
    return out;
}

std::vector<const Endpoint *> Registry::endpoints() const
{
    std::vector<const Endpoint *> out;
    for (const auto &[id, e] : m_endpoints) out.push_back(&e);
    std::stable_sort(out.begin(), out.end(), [](const Endpoint *a, const Endpoint *b) {
        return std::tie(a->kind, a->name) < std::tie(b->kind, b->name);
    });
    return out;
}

std::vector<DmxOverlap> Registry::dmxOverlaps() const
{
    // The device that holds each channel of each (output, universe), and the overlaps found
    std::map<std::tuple<std::uint64_t, int, int>, std::uint64_t> held;
    std::vector<DmxOverlap> out;
    for (const auto &[id, d] : m_devices) {
        if (d.kind != Kind::Dmx) continue;
        for (const Patch &p : d.patches) {
            if (p.direction != Direction::Out) continue; // an input reads its circuits, it does not write them
            for (const Address &a : d.addresses) {
                const auto [first, width] = dmxChannels(d, p, a);
                for (int c = first; c && c < first + width; ++c) {
                    const auto slot = std::make_tuple(p.endpoint, p.universe, c);
                    const auto it = held.find(slot);
                    if (it == held.end()) {
                        held[slot] = id;
                    } else if (it->second != id) {
                        out.push_back({p.endpoint, p.universe, c, it->second, id});
                    }
                }
            }
        }
    }
    return out;
}

std::string Registry::patchProblem(const Device &d) const
{
    for (const Patch &p : d.patches) {
        const Endpoint *e = findEndpoint(p.endpoint);
        if (!e) continue; // not there yet: the device is offline until it is
        if (!allowed(d.kind, e->kind, p.direction))
            return std::string(name(d.kind)) + " cannot be patched on " + name(e->kind) + (p.direction == Direction::In ? " in" : " out");
        if (d.kind == Kind::Dmx && (p.universe < 1 || p.universe > kMaxUniverse)) return "The universe is not within 1 to " + std::to_string(kMaxUniverse);
        if (d.kind == Kind::Dmx && (p.start < 1 || p.start > kChannelCount)) return "The start address is not within 1 to 512";
        if (e->kind == Kind::Audio && p.channel < 1) return "The audio channel is not 1 or more";
    }
    return {};
}

bool Registry::changed(std::uint64_t id, const std::string &path, double value)
{
    const auto k = std::make_pair(id, path);
    const auto it = m_last.find(k);
    if (it != m_last.end() && it->second == value) return false;
    m_last[k] = value;
    return true;
}

std::optional<double> Registry::last(std::uint64_t id, const std::string &path) const
{
    const auto it = m_last.find({id, path});
    if (it == m_last.end()) return std::nullopt;
    return it->second;
}

void Registry::forgetSent(std::uint64_t id)
{
    for (auto it = m_last.begin(); it != m_last.end();) it = it->first.first == id ? m_last.erase(it) : std::next(it);
}

std::string Registry::toJson() const
{
    Json devices = Json::array();
    for (const auto &[id, d] : m_devices)
        if (d.manual) devices.push_back(deviceJson(d));
    Json endpoints = Json::array();
    for (const auto &[id, e] : m_endpoints)
        if (e.manual) endpoints.push_back(endpointJson(e));
    Json ids = Json::object();
    for (const auto &[k, id] : m_ids) ids[k] = id;
    return Json{{"devices", devices}, {"endpoints", endpoints}, {"ids", ids}}.dump();
}

bool Registry::fromJson(const std::string &json)
{
    try {
        const Json j = parse(json);
        if (!j.is_object()) return false;
        std::map<std::string, std::uint64_t> ids;
        const Json idList = j.contains("ids") ? j.at("ids") : Json::object();
        if (idList.is_object())
            for (const auto &[k, v] : idList.items())
                if (v.is_number_unsigned() && v.get<std::uint64_t>() > 0) ids[k] = v.get<std::uint64_t>();
        std::vector<Device> devices;
        const Json list = j.contains("devices") ? j.at("devices") : Json::array();
        if (list.is_array())
            for (const Json &e : list)
                if (auto d = deviceFrom(e)) devices.push_back(std::move(*d));
        std::vector<Endpoint> endpoints;
        const Json endpointList = j.contains("endpoints") ? j.at("endpoints") : Json::array();
        if (endpointList.is_array())
            for (const Json &e : endpointList)
                if (auto x = endpointFrom(e)) endpoints.push_back(std::move(*x));

        // Replaces the things made by hand; the ones found on the network stay, with the id the text keeps for them (or a new one)
        std::vector<Device> foundDevices;
        for (auto &[id, d] : m_devices)
            if (!d.manual) foundDevices.push_back(std::move(d));
        std::vector<Endpoint> foundEndpoints;
        for (auto &[id, e] : m_endpoints)
            if (!e.manual) foundEndpoints.push_back(std::move(e));
        m_devices.clear();
        m_endpoints.clear();
        m_ids = std::move(ids);
        m_last.clear();
        m_next = 1;
        for (const auto &[k, id] : m_ids) m_next = std::max(m_next, id + 1);
        for (Endpoint &e : endpoints) {
            e.manual = true;
            if (e.id && m_endpoints.count(e.id)) e.id = 0; // twice the same id in the text: the second takes its key's
            put(std::move(e));
        }
        for (Device &d : devices) {
            d.manual = true;
            if (d.id && m_devices.count(d.id)) d.id = 0;
            put(std::move(d));
        }
        for (Endpoint &e : foundEndpoints) {
            e.id = 0;
            put(std::move(e));
        }
        for (Device &d : foundDevices) {
            d.id = 0;
            put(std::move(d));
        }
        return true;
    } catch (const Json::exception &) {
        return false;
    }
}

} // namespace pxs::core::device
