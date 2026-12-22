// The JSON of devices, endpoints and the registry: read whole or not at all, a member of another type is its default.
#include <pxs/core/device/device.h>
#include <pxs/core/dmx/frame.h>

#include "json_bounded.h"
#include "json_read.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <type_traits>

namespace pxs::core::device {

namespace {

using Json = nlohmann::json;
using jsonread::finite;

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

// A name that is not UTF-8 (a port as the system says it) is written with U+FFFD: a show is saved, it does not throw
std::string dumpText(const Json &j)
{
    return j.dump(-1, ' ', false, Json::error_handler_t::replace);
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

std::string toJson(const Device &d)
{
    return dumpText(deviceJson(d));
}

std::optional<Device> fromJson(const std::string &json)
{
    try {
        return deviceFrom(parse(json));
    } catch (const Json::exception &) { // a member of another type than the one expected
        return std::nullopt;
    }
}

std::string toJson(const Endpoint &e)
{
    return dumpText(endpointJson(e));
}

std::optional<Endpoint> endpointFromJson(const std::string &json)
{
    try {
        return endpointFrom(parse(json));
    } catch (const Json::exception &) {
        return std::nullopt;
    }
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
    return dumpText(Json{{"devices", devices}, {"endpoints", endpoints}, {"ids", ids}});
}

bool Registry::fromJson(const std::string &json)
{
    // All or nothing: the text is read into a registry of its own, and this one is replaced only when every part of it is good
    try {
        const Json j = parse(json);
        if (!j.is_object()) return false;
        std::map<std::string, std::uint64_t> ids;
        if (j.contains("ids")) {
            const Json &idList = j.at("ids");
            if (!idList.is_object()) return false;
            for (const auto &[k, v] : idList.items()) {
                if (!v.is_number_unsigned() || v.get<std::uint64_t>() == 0) return false;
                ids[k] = v.get<std::uint64_t>();
            }
        }
        std::vector<Device> devices;
        if (j.contains("devices")) {
            const Json &list = j.at("devices");
            if (!list.is_array()) return false;
            for (const Json &e : list) {
                auto d = deviceFrom(e);
                if (!d) return false;
                devices.push_back(std::move(*d));
            }
        }
        std::vector<Endpoint> endpoints;
        if (j.contains("endpoints")) {
            const Json &list = j.at("endpoints");
            if (!list.is_array()) return false;
            for (const Json &e : list) {
                auto x = endpointFrom(e);
                if (!x) return false;
                endpoints.push_back(std::move(*x));
            }
        }
        // An id belongs to one thing, a device or an endpoint: the same id twice is a text that cannot be read as it is
        std::set<std::uint64_t> taken;
        for (const Endpoint &e : endpoints)
            if (e.id && !taken.insert(e.id).second) return false;
        for (const Device &d : devices)
            if (d.id && !taken.insert(d.id).second) return false;

        Registry next;
        for (const auto &[k, id] : ids) next.bind(k, id);
        for (const auto &[k, id] : next.m_ids) next.m_next = std::max(next.m_next, id + 1);
        for (Endpoint &e : endpoints) {
            e.manual = true;
            next.put(std::move(e));
        }
        for (Device &d : devices) {
            d.manual = true;
            next.put(std::move(d));
        }
        // What was found on the network stays, with the id the text keeps for it (or a new one); the patches of what was found follow
        // the new ids of its endpoints
        std::map<std::uint64_t, std::uint64_t> moved;
        for (const auto &[id, e] : m_endpoints) {
            if (e.manual) continue;
            Endpoint found = e;
            found.id = 0;
            moved[id] = next.put(std::move(found));
        }
        for (const auto &[id, d] : m_devices) {
            if (d.manual) continue;
            Device found = d;
            found.id = 0;
            for (Patch &p : found.patches) {
                const auto to = moved.find(p.endpoint);
                if (to != moved.end()) p.endpoint = to->second;
            }
            next.put(std::move(found));
        }
        *this = std::move(next);
        return true;
    } catch (const Json::exception &) {
        return false;
    }
}

} // namespace pxs::core::device
