// The animations' JSON: the format of NyxMap's projects for the tracks (pxs-qt's animTrackToJson), read with the same leniency (a value that
// is not of its type gives the default, every clamp kept) and bounded (kMax… of animation.h and interaction.h). A track that is not
// interpolated says so ("interpolate": false) and keeps its keys as any track does.
#include "interaction_json.h"

#include <pxs/core/animation/animation.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace pxs::core::animation {
namespace {

using interaction::json::Json;
namespace ij = interaction::json;

const char *const kWaveKeys[] = {"sine", "triangle", "saw", "square", "random", "smooth_random"};
const char *const kLoopKeys[] = {"once", "loop", "pingpong"};

// ---- reading as Qt's QJsonValue does: what is not of the type asked gives the default

std::string text(const Json &o, const char *k)
{
    const auto it = o.find(k);
    return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
}
bool boolean(const Json &o, const char *k, bool def)
{
    const auto it = o.find(k);
    return it != o.end() && it->is_boolean() ? it->get<bool>() : def;
}
double number(const Json &o, const char *k, double def)
{
    const auto it = o.find(k);
    return it != o.end() && it->is_number() ? it->get<double>() : def;
}
double finite(double v, double def) { return std::isfinite(v) ? v : def; }
double numberOf(const Json &v, double def) { return v.is_number() ? finite(v.get<double>(), def) : def; }
// A whole number within int's range; else the default (QJsonValue::toInt)
int integer(const Json &v, int def)
{
    if (!v.is_number()) return def;
    const double d = v.get<double>();
    if (!std::isfinite(d) || d != std::floor(d) || d < double(std::numeric_limits<int>::min()) || d > double(std::numeric_limits<int>::max()))
        return def;
    return int(d);
}
int integer(const Json &o, const char *k, int def)
{
    const auto it = o.find(k);
    return it == o.end() ? def : integer(*it, def);
}
const Json &member(const Json &o, const char *k)
{
    static const Json null;
    const auto it = o.find(k);
    return it == o.end() ? null : *it;
}
const Json &arrayOf(const Json &o, const char *k)
{
    static const Json empty = Json::array();
    const Json &v = member(o, k);
    return v.is_array() ? v : empty;
}
const Json &objectOf(const Json &v)
{
    static const Json empty = Json::object();
    return v.is_object() ? v : empty;
}
bool fits(const std::string &s) { return s.size() <= interaction::kMaxText; }

// An id as the file keeps it: a whole number the JSON can hold exactly (below 2^53)
bool wholeId(const Json &v, std::uint64_t *out)
{
    if (!v.is_number()) return false;
    const double d = v.get<double>();
    if (!(d >= 0 && d <= 9007199254740991.0) || std::floor(d) != d) return false;
    *out = std::uint64_t(d);
    return true;
}

template <std::size_t N> int keyIndex(const char *const (&keys)[N], const std::string &k, int fallback)
{
    for (std::size_t i = 0; i < N; ++i)
        if (k == keys[i]) return int(i);
    return fallback;
}

// ---- base64 (RFC 4648, with padding) for a blob argument

std::string base64Encode(const Blob &data)
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < data.size(); i += 3) {
        const std::size_t n = std::min<std::size_t>(3, data.size() - i);
        const std::uint32_t v = (std::uint32_t(data[i]) << 16) | (n > 1 ? std::uint32_t(data[i + 1]) << 8 : 0u) | (n > 2 ? std::uint32_t(data[i + 2]) : 0u);
        out += alphabet[(v >> 18) & 63];
        out += alphabet[(v >> 12) & 63];
        out += n > 1 ? alphabet[(v >> 6) & 63] : '=';
        out += n > 2 ? alphabet[v & 63] : '=';
    }
    return out;
}

// What is there of it (QByteArray::fromBase64 stops at what it cannot read); false: past the limit
bool base64Decode(const std::string &s, Blob *out)
{
    Blob data;
    std::uint32_t bits = 0;
    int have = 0;
    for (const char c : s) {
        std::uint32_t v;
        if (c >= 'A' && c <= 'Z') v = std::uint32_t(c - 'A');
        else if (c >= 'a' && c <= 'z') v = std::uint32_t(c - 'a' + 26);
        else if (c >= '0' && c <= '9') v = std::uint32_t(c - '0' + 52);
        else if (c == '+' || c == '-') v = 62;
        else if (c == '/' || c == '_') v = 63;
        else if (c == '=') break;
        else continue;
        bits = (bits << 6) | v;
        have += 6;
        if (have >= 8) {
            have -= 8;
            data.push_back(std::uint8_t((bits >> have) & 0xFF));
            if (data.size() > kMaxBlobBytes) return false;
        }
    }
    *out = std::move(data);
    return true;
}

// ---- the typed arguments of a key: [tag, value] pairs with OSC's tags

Json argsJson(const std::vector<Value> &args)
{
    Json out = Json::array();
    const auto floats = [&out](const auto &vec) {
        for (const float f : vec) out.push_back(Json::array({"f", double(f)}));
    };
    for (const Value &a : args) {
        if (a.isNil()) out.push_back(Json::array({"N"}));
        else if (const auto *b = a.get<bool>()) out.push_back(Json::array({*b ? "T" : "F"}));
        else if (const auto *i = a.get<std::int32_t>()) out.push_back(Json::array({"i", double(*i)}));
        else if (const auto *h = a.get<std::int64_t>()) out.push_back(Json::array({"h", std::to_string(*h)}));
        else if (const auto *f = a.get<float>()) out.push_back(Json::array({"f", double(*f)}));
        else if (const auto *d = a.get<double>()) out.push_back(Json::array({"d", *d}));
        else if (const auto *s = a.get<std::string>()) out.push_back(Json::array({"s", *s}));
        else if (const auto *blob = a.get<Blob>()) out.push_back(Json::array({"b", base64Encode(*blob)}));
        else if (const auto *v2 = a.get<Vec2>()) floats(*v2);
        else if (const auto *v3 = a.get<Vec3>()) floats(*v3);
        else if (const auto *v4 = a.get<Vec4>()) floats(*v4);
    }
    return out;
}

bool readArgs(const Json &array, std::vector<Value> *out)
{
    if (array.size() > kMaxArguments) return false;
    std::vector<Value> args;
    for (const Json &x : array) {
        if (!x.is_array() || x.empty() || !x[0].is_string()) continue;
        const std::string tag = x[0].get<std::string>();
        const Json &v = x.size() > 1 ? x[1] : Json();
        if (tag == "N") args.emplace_back(Nil{});
        else if (tag == "T" || tag == "F") args.emplace_back(tag == "T");
        else if (tag == "i") args.emplace_back(std::int32_t(integer(v, 0)));
        else if (tag == "h") {
            std::int64_t n = 0;
            if (v.is_string()) {
                const std::string s = v.get<std::string>();
                std::size_t used = 0;
                try {
                    n = std::stoll(s, &used);
                } catch (...) {
                    n = 0;
                }
            }
            args.emplace_back(n);
        } else if (tag == "f") args.emplace_back(float(numberOf(v, 0)));
        else if (tag == "d") args.emplace_back(numberOf(v, 0));
        else if (tag == "s") {
            std::string s = v.is_string() ? v.get<std::string>() : std::string();
            if (!fits(s)) return false;
            args.emplace_back(std::move(s));
        } else if (tag == "b") {
            Blob blob;
            if (v.is_string() && !base64Decode(v.get<std::string>(), &blob)) return false;
            args.emplace_back(std::move(blob));
        }
    }
    *out = std::move(args);
    return true;
}

// ---- a track

Json keyJson(const timeline::Key &k, bool color)
{
    Json kv = Json::array({k.t});
    if (color) kv.push_back(Json::array({k.rgb[0], k.rgb[1], k.rgb[2]}));
    else kv.push_back(k.v);
    Json handles = Json::object();
    if (k.hasIn()) handles["in"] = Json::array({k.inDt, k.inDv});
    if (k.hasOut()) handles["out"] = Json::array({k.outDt, k.outDv});
    if (!k.args.empty()) handles["args"] = argsJson(k.args);
    const bool more = k.isCurrentValue || !handles.empty();
    if (k.curve == timeline::kHold) kv.push_back("hold");
    else if (k.curve == timeline::kBezier) kv.push_back("bezier");
    else if (k.curve != 3 || more) kv.push_back(k.curve);
    if (k.isCurrentValue) kv.push_back("current");
    if (!handles.empty()) kv.push_back(std::move(handles));
    return kv;
}

void writeTrack(const Track &t, Json &o)
{
    if (t.unitCurve) o["unit_curve"] = true;
    if (!t.filters.empty()) {
        Json filters = Json::array();
        for (const interaction::Stage &s : t.filters) filters.push_back(ij::write(s));
        o["filters"] = std::move(filters);
    }
    if (t.isPoint()) {
        o["type"] = "point2d";
        if (!t.enabled) o["enable"] = false;
        Json axes = Json::array();
        for (const Track &axis : t.axes) {
            Json value = Json::object();
            writeTrack(axis, value);
            axes.push_back(std::move(value));
        }
        o["axes"] = std::move(axes);
        return;
    }
    if (t.color) o["type"] = "color";
    else if (!t.interpolate) o["interpolate"] = false;
    if (!t.enabled) o["enable"] = false;
    if (t.oscillating) {
        const timeline::Oscillator &w = t.oscillator;
        o["oscillator"] = Json{{"wave", kWaveKeys[std::clamp(int(w.wave), 0, timeline::kWaveCount - 1)]},
                               {"period", w.period},
                               {"center", w.center},
                               {"amplitude", w.amplitude},
                               {"phase", w.phase},
                               {"seed", double(w.seed)}};
    }
    Json keys = Json::array();
    for (const timeline::Key &k : t.keys) keys.push_back(keyJson(k, t.color));
    if (!keys.empty()) o["keys"] = std::move(keys); // an oscillator keeps the curve it had, should it go back to it
}

bool readTrack(const Json &o, Track *out, double duration, bool axis = false)
{
    Track t;
    const Json &filters = arrayOf(o, "filters");
    if (filters.size() > interaction::kMaxStages) return false;
    for (const Json &f : filters) {
        if (!f.is_object()) continue;
        interaction::Stage s;
        if (!ij::read(f, &s)) return false;
        t.filters.push_back(std::move(s));
    }
    t.unitCurve = boolean(o, "unit_curve", false);
    const std::string type = text(o, "type");
    t.enabled = boolean(o, "enable", true);
    if (type == "point2d" && !axis) {
        const Json &axes = arrayOf(o, "axes");
        if (axes.size() == 2)
            for (const Json &value : axes) {
                Track child;
                // children are scalar: no nested groups
                if (!readTrack(objectOf(value), &child, duration, true)) return false;
                t.axes.push_back(std::move(child));
            }
        sortKeys(t);
        *out = std::move(t);
        return true;
    }
    t.color = type == "color" && !axis;
    t.interpolate = t.color || boolean(o, "interpolate", true);
    if (o.contains("oscillator")) {
        const Json &w = objectOf(member(o, "oscillator"));
        t.oscillating = true;
        t.oscillator.wave = timeline::Wave(keyIndex(kWaveKeys, text(w, "wave"), 0));
        t.oscillator.period = std::clamp(finite(number(w, "period", 1), 1), 0.01, 36000.0);
        t.oscillator.center = finite(number(w, "center", 0.5), 0.5);
        t.oscillator.amplitude = finite(number(w, "amplitude", 0.5), 0.5);
        t.oscillator.phase = finite(number(w, "phase", 0), 0);
        t.oscillator.seed = std::uint32_t(std::clamp(finite(number(w, "seed", 1), 1), 0.0, 4294967295.0));
    }
    const Json &keys = arrayOf(o, "keys");
    if (keys.size() > kMaxKeys) return false;
    for (const Json &kv : keys) {
        if (!kv.is_array() || kv.size() < 2) continue;
        timeline::Key key;
        if (t.color) {
            const Json &rgb = kv[1];
            if (!rgb.is_array() || rgb.size() != 3 || !rgb[0].is_number() || !rgb[1].is_number() || !rgb[2].is_number()) continue;
            for (std::size_t c = 0; c < 3; ++c) key.rgb[c] = std::clamp(finite(rgb[c].get<double>(), 0), 0.0, 1.0);
        } else if (!kv[1].is_number()) {
            continue;
        } else {
            key.v = finite(kv[1].get<double>(), 0);
        }
        key.t = std::clamp(numberOf(kv[0], 0), 0.0, duration);
        key.curve = 3;
        for (std::size_t i = 2; i < kv.size(); ++i) {
            const Json &x = kv[i];
            if (x.is_number()) key.curve = std::clamp(integer(x, 3), 0, 5);
            else if (x.is_string() && x.get<std::string>() == "hold") key.curve = timeline::kHold;
            else if (x.is_string() && x.get<std::string>() == "bezier") key.curve = timeline::kBezier;
            else if (x.is_string() && x.get<std::string>() == "current") key.isCurrentValue = t.keys.empty(); // the first key only
            else if (x.is_object()) {
                const Json &in = arrayOf(x, "in"), &out2 = arrayOf(x, "out");
                if (in.size() == 2) key.inDt = std::min(0.0, numberOf(in[0], 0)), key.inDv = numberOf(in[1], 0);
                if (out2.size() == 2) key.outDt = std::max(0.0, numberOf(out2[0], 0)), key.outDv = numberOf(out2[1], 0);
                if (!readArgs(arrayOf(x, "args"), &key.args)) return false;
            }
        }
        t.keys.push_back(std::move(key));
    }
    sortKeys(t);
    // "the current value" is the first key's, once they are in time order: one that sorted past it is a plain key
    for (std::size_t i = 1; i < t.keys.size(); ++i) t.keys[i].isCurrentValue = false;
    if (t.color) {
        t.oscillating = false;
        for (timeline::Key &key : t.keys)
            if (key.curve == timeline::kBezier) key.curve = 3;
    }
    *out = std::move(t);
    return true;
}

// ---- an animation

void writeTransport(const Animation &a, Json &o)
{
    o["duration"] = a.duration;
    o["loop"] = kLoopKeys[std::clamp(int(a.loop), 0, 2)];
    if (a.repeat > 0) o["repeat"] = a.repeat;
    if (a.speed != 1.0) o["speed"] = a.speed;
}

void readTransport(const Json &o, Animation *a)
{
    a->duration = std::clamp(finite(number(o, "duration", 4), 4), timeline::Transport::kMinDuration, kMaxDuration);
    a->loop = timeline::Loop(keyIndex(kLoopKeys, text(o, "loop"), 1));
    a->repeat = std::clamp(integer(o, "repeat", 0), 0, 100000);
    a->speed = std::clamp(finite(number(o, "speed", 1), 1), 0.0, 10.0);
}

Json writeDefinition(const Animation &a)
{
    Json o{{"id", double(a.id)}, {"name", a.name}};
    writeTransport(a, o);
    Json tracks = Json::array();
    for (const Track &t : a.tracks) {
        Json data = Json::object();
        writeTrack(t, data);
        data["name"] = t.name;
        data["slug"] = t.slug;
        data["holder"] = double(t.holder);
        data["path"] = t.path;
        tracks.push_back(std::move(data));
    }
    o["tracks"] = std::move(tracks);
    return o;
}

bool readDefinition(const Json &o, Animation *out)
{
    std::uint64_t identity = 0;
    if (!o.is_object() || !wholeId(member(o, "id"), &identity) || identity < 1 || !member(o, "tracks").is_array()) return false;
    const Json &tracks = member(o, "tracks");
    if (tracks.size() > kMaxTracks) return false;
    Animation a;
    a.id = identity;
    a.name = text(o, "name");
    if (!fits(a.name)) return false;
    readTransport(o, &a);
    for (const Json &data : tracks) {
        std::uint64_t holder = 0;
        const Json &h = member(data, "holder");
        if (!data.is_object() || !member(data, "path").is_string() || (!h.is_null() && !wholeId(h, &holder))) return false;
        Track t;
        if (!readTrack(data, &t, a.duration)) return false;
        t.name = text(data, "name");
        t.slug = text(data, "slug");
        t.holder = holder;
        t.path = text(data, "path");
        if (!fits(t.name) || !fits(t.slug) || !fits(t.path)) return false;
        if (t.isPoint())
            for (std::size_t c = 0; c < 2; ++c) {
                t.axes[c].holder = t.holder;
                t.axes[c].path = t.path + (c ? "/y" : "/x");
            }
        a.tracks.push_back(std::move(t));
    }
    *out = std::move(a);
    return true;
}

} // namespace

std::string toJson(const Animation &animation) { return ij::dump(writeDefinition(animation)); }

std::optional<Animation> animationFromJson(std::string_view json)
{
    const auto v = ij::parse(json);
    Animation a;
    if (!v || !readDefinition(*v, &a)) return std::nullopt;
    return a;
}

std::string snapshotToJson(const Animation &animation)
{
    Json snapshot = writeDefinition(animation);
    const char *state = animation.state == timeline::State::Playing ? "playing"
                        : animation.state == timeline::State::Paused ? "paused" : "stopped";
    snapshot["transport"] = Json{{"state", state}, {"clock", animation.clock},
                                 {"oscillator_offset", animation.oscillatorOffset}, {"reversed", animation.reversed}};
    return ij::dump(snapshot);
}

std::optional<Animation> animationSnapshotFromJson(std::string_view json)
{
    const auto v = ij::parse(json);
    Animation a;
    if (!v || !readDefinition(*v, &a)) return std::nullopt;
    const Json &transport = objectOf(member(*v, "transport"));
    if (transport.empty()) return std::nullopt;
    const std::string state = text(transport, "state");
    if (state == "playing") a.state = timeline::State::Playing;
    else if (state == "paused") a.state = timeline::State::Paused;
    else if (state != "stopped") return std::nullopt;
    const double length = a.length();
    a.clock = std::clamp(finite(number(transport, "clock", 0), 0), 0.0, std::isfinite(length) ? length : kMaxDuration * 100000);
    a.oscillatorOffset = finite(number(transport, "oscillator_offset", 0), 0);
    a.reversed = boolean(transport, "reversed", false);
    return a;
}

} // namespace pxs::core::animation
