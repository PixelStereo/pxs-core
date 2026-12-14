#include <pxs/core/controls/control.h>

#include "json_bounded.h"
#include "json_read.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace pxs::core::controls {
namespace {

using jsonread::Json;

Json parseObject(std::string_view text)
{
    Json v = jsonbound::parseBounded(text);
    return v.is_object() ? v : Json::object();
}

std::string dumpText(const Json &j)
{
    return j.dump(-1, ' ', false, Json::error_handler_t::replace);
}

// The first `n` characters of a UTF-8 text (never half of one)
std::string left(const std::string &s, std::size_t n)
{
    std::size_t i = 0, chars = 0;
    while (i < s.size() && chars < n) {
        ++i;
        while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
        ++chars;
    }
    return s.substr(0, i);
}

std::size_t characters(const std::string &s)
{
    std::size_t n = 0;
    for (const char ch : s)
        if ((static_cast<unsigned char>(ch) & 0xC0) != 0x80) ++n;
    return n;
}

// An id is written as a string (a JSON number would lose a 64-bit one); anything that is not one is 0
std::uint64_t idOf(const Json &o, const char *k)
{
    const std::string s = jsonread::text(o, k);
    if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos || s.size() > 20) return 0;
    try {
        return std::stoull(s);
    } catch (...) {
        return 0;
    }
}
std::string idText(std::uint64_t id)
{
    return std::to_string(id);
}

double finite(double v, double fallback)
{
    return std::isfinite(v) ? v : fallback;
}
double numberAt(const Json &o, const char *k, double def)
{
    return finite(jsonread::number(o, k, def), def);
}

bool isLetter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

Json ballsToJson(const std::vector<Ball> &balls)
{
    Json list = Json::array();
    for (const Ball &b : balls) list.push_back(jsonbound::parseBounded(b.toJson()));
    return list;
}

Json filtersJson(const std::vector<interaction::Stage> &stages)
{
    Json list = Json::array();
    for (const interaction::Stage &s : stages) list.push_back(jsonbound::parseBounded(interaction::toJson(s)));
    return list;
}

std::vector<interaction::Stage> filtersOf(const Json &array)
{
    std::vector<interaction::Stage> out;
    if (!array.is_array()) return out;
    for (const Json &v : array) {
        if (!v.is_object() || out.size() >= static_cast<std::size_t>(kFiltersMax)) continue;
        if (auto stage = interaction::stageFromJson(dumpText(v))) out.push_back(std::move(*stage));
    }
    return out;
}

} // namespace

// ---- Physics, Ball

std::string Physics::toJson() const
{
    return dumpText(
        Json{{"mode", mode}, {"friction", friction}, {"attraction", attraction}, {"tension", tension}, {"wall", wall}, {"rate", rate}});
}

void Physics::apply(std::string_view json)
{
    const Json p = parseObject(json);
    const auto number = [&](const char *key, double lo, double hi, double &into) {
        const auto it = p.find(key);
        if (it != p.end() && it->is_number() && std::isfinite(it->get<double>())) into = std::clamp(it->get<double>(), lo, hi);
    };
    if (const auto it = p.find("mode"); it != p.end() && it->is_number())
        mode = std::clamp(jsonread::integer(*it, mode), static_cast<int>(None), static_cast<int>(MassSpring));
    number("friction", 0, physics::kFrictionMax, friction);
    number("attraction", 0, physics::kAttractionMax, attraction);
    number("tension", 0, physics::kTensionMax, tension);
    number("wall", 0, physics::kWallMax, wall);
    number("rate", physics::kRateMin, physics::kRateMax, rate);
}

std::string Ball::cleanAddress(const std::string &a)
{
    return a.empty() || (a[0] == '/' && a.size() < 200) ? a : std::string();
}

std::string Ball::toJson() const
{
    return dumpText(Json{{"name", name},
                         {"x", px},
                         {"y", py},
                         {"accent", accent},
                         {"minX", minX},
                         {"maxX", maxX},
                         {"minY", minY},
                         {"maxY", maxY},
                         {"own", own},
                         {"physics", jsonbound::parseBounded(physics.toJson())}});
}

void Ball::apply(std::string_view json)
{
    const Json o = parseObject(json);
    if (const auto it = o.find("name"); it != o.end() && it->is_string()) name = left(it->get<std::string>(), 30);
    if (const auto it = o.find("x"); it != o.end() && it->is_string()) px = cleanAddress(it->get<std::string>());
    if (const auto it = o.find("y"); it != o.end() && it->is_string()) py = cleanAddress(it->get<std::string>());
    if (o.contains("accent")) {
        const std::string a = jsonread::text(o, "accent");
        std::string lower = a;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        accent = a.size() == 7 && a[0] == '#' ? lower : std::string();
    }
    const auto number = [&](const char *key, double &into) {
        const auto it = o.find(key);
        if (it != o.end() && it->is_number() && std::isfinite(it->get<double>())) into = it->get<double>();
    };
    number("minX", minX), number("maxX", maxX), number("minY", minY), number("maxY", maxY);
    if (!(maxX > minX)) maxX = minX + 1;
    if (!(maxY > minY)) maxY = minY + 1;
    if (const auto it = o.find("own"); it != o.end() && it->is_boolean()) own = it->get<bool>();
    if (const auto it = o.find("physics"); it != o.end() && it->is_object()) physics.apply(dumpText(*it));
}

// ---- Control

std::string Control::cleanWidget(const std::string &w)
{
    if (w.size() > 12) return {};
    std::string out;
    for (const char ch : w) {
        if (!isLetter(ch)) return {};
        out += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

std::string Control::cleanAccent(const std::string &a)
{
    if (a.size() != 7 || a[0] != '#') return {};
    std::string out = "#";
    for (std::size_t i = 1; i < 7; ++i) {
        const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(a[i])));
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return {};
        out += c;
    }
    return out;
}

std::vector<std::pair<std::string, std::string>> Control::numberSources() const
{
    std::vector<std::pair<std::string, std::string>> out;
    switch (kind) {
    case Kind::Slider: out.push_back({name, std::string()}); break;
    case Kind::Pad:
        out.push_back({name + " X", "x"});
        out.push_back({name + " Y", "y"});
        break;
    case Kind::Adsr:
        for (int i = 0; i < 4; ++i) out.push_back({kAdsrKeys[i], kAdsrKeys[i]});
        break;
    case Kind::Multi:
        for (int i = 0; i < count; ++i) out.push_back({"Slider " + std::to_string(i + 1), std::to_string(i + 1)});
        break;
    case Kind::Points:
        for (int i = 0; i < count; ++i) {
            out.push_back({"Point " + std::to_string(i + 1) + " X", "p" + std::to_string(i + 1) + "/x"});
            out.push_back({"Point " + std::to_string(i + 1) + " Y", "p" + std::to_string(i + 1) + "/y"});
        }
        break;
    default: break;
    }
    return out;
}

std::vector<std::string> Control::boundPaths() const
{
    std::vector<std::string> out;
    for (const std::string *p : {&boundParam, &boundParam2})
        if (!p->empty()) out.push_back(*p);
    for (const Ball &b : balls)
        for (const std::string *p : {&b.px, &b.py})
            if (!p->empty()) out.push_back(*p);
    return out;
}

std::array<double, 4> Control::pointRange(std::size_t i) const
{
    return i < balls.size() ? std::array<double, 4>{balls[i].minX, balls[i].maxX, balls[i].minY, balls[i].maxY}
                            : std::array<double, 4>{min, max, min, max};
}

bool Control::moving() const
{
    if (kind == Kind::Points && !balls.empty()) {
        for (std::size_t i = 0; i < balls.size(); ++i)
            if (physicsOf(i).on()) return true;
        return false;
    }
    return physical() && physics.on();
}

const char *Control::kindKey(Kind k)
{
    static const char *const keys[] = {"slider", "toggle", "choice", "button", "color", "pad", "group", "adsr", "multi", "points", "text"};
    return keys[std::clamp(static_cast<int>(k), 0, kKindCount - 1)];
}

Control::Kind Control::kindFromKey(std::string_view s)
{
    for (int k = 0; k < kKindCount; ++k)
        if (s == kindKey(static_cast<Kind>(k))) return static_cast<Kind>(k);
    return Kind::Slider;
}

const char *Control::kindName(Kind k)
{
    static const char *const names[] = {"Slider", "Toggle", "Selector",     "Button",          "Color", "2D Slider",
                                        "Group",  "ADSR",   "Multi-slider", "Multi-point pad", "Text"};
    return names[std::clamp(static_cast<int>(k), 0, kKindCount - 1)];
}

double Control::clamped(double v) const
{
    if (!std::isfinite(v)) return value;
    switch (kind) {
    case Kind::Slider:
    case Kind::Pad: return std::clamp(v, std::min(min, max), std::max(min, max)); // (a pad's Y: the same range)
    case Kind::Toggle:
    case Kind::Button: return v >= 0.5 ? 1.0 : 0.0;
    case Kind::Choice: return choices.empty() ? 0.0 : std::clamp(std::round(v), 0.0, static_cast<double>(choices.size() - 1));
    case Kind::Color:
    case Kind::Adsr:
    case Kind::Multi:
    case Kind::Points:
    case Kind::Text:
    case Kind::Group: return value;
    }
    return value;
}

std::vector<double> Control::numbers() const
{
    switch (kind) {
    case Kind::Color: return {rgb[0], rgb[1], rgb[2]};
    case Kind::Pad: return {value, value2};
    case Kind::Adsr: return {adsr[0], adsr[1], adsr[2], adsr[3]};
    case Kind::Multi: return multi;
    case Kind::Points: {
        std::vector<double> flat;
        for (const auto &q : points) flat.push_back(q[0]), flat.push_back(q[1]);
        return flat;
    }
    case Kind::Text:
        return {static_cast<double>(std::hash<std::string>()(text) & 0xFFFFFFFFu),
                static_cast<double>(characters(text))}; // not the words: enough to see that they changed
    default: return {value};
    }
}

std::string Control::toJson() const
{
    Json o{{"id", idText(id)}, {"name", name}, {"key", key}, {"kind", kindKey(kind)}};
    if (group) o["group"] = idText(group);
    if (span != 1) o["span"] = span;
    if (!boundLabel.empty() && physTarget) o["boundLabel"] = boundLabel;
    if (signal) o["signal"] = true;
    if (readOnly) o["readonly"] = true;
    if (ownRange) o["ownRange"] = true;
    if (bound()) {
        Json b{{"scope", idText(boundScope)}, {"param", boundParam}};
        if (!boundParam2.empty()) b["param2"] = boundParam2;
        if (!boundLabel.empty()) b["label"] = boundLabel;
        o["bind"] = b;
    }
    if (physTarget) o["physicsOf"] = Json{{"id", idText(physTarget)}, {"key", physKey}};
    if (!targets.empty()) {
        Json list = Json::array();
        for (const Target &t : targets)
            list.push_back(Json{
                {"scope", idText(t.scope)}, {"path", t.path}, {"min", t.outMin}, {"max", t.outMax}, {"curve", t.curve}, {"axis", t.axis}});
        o["targets"] = list;
        if (feedback >= 0) o["feedback"] = feedback;
    }
    if (!widget.empty()) o["widget"] = widget;
    if (!accent.empty()) o["accent"] = accent;
    if (curve != 1) o["curve"] = curve;
    if (!filters.empty()) o["filters"] = filtersJson(filters);
    if (physical()) o["physics"] = jsonbound::parseBounded(physics.toJson());
    if (gw > 0 && gh > 0) o["layout"] = Json{{"x", gx}, {"y", gy}, {"w", gw}, {"h", gh}};
    switch (kind) {
    case Kind::Group: o["columns"] = columns; break;
    case Kind::Pad:
        o["min"] = min;
        o["max"] = max;
        o["step"] = step;
        o["default"] = def;
        o["x"] = value;
        o["y"] = value2;
        break;
    case Kind::Slider:
        o["min"] = min;
        o["max"] = max;
        o["step"] = step;
        o["default"] = def;
        o["value"] = value;
        if (!unit.empty()) o["unit"] = unit;
        break;
    case Kind::Toggle: o["value"] = value >= 0.5; break;
    case Kind::Button: break; // never saved down
    case Kind::Choice:
        o["choices"] = choices;
        o["value"] = static_cast<int>(value);
        break;
    case Kind::Color: o["rgb"] = Json::array({rgb[0], rgb[1], rgb[2]}); break;
    case Kind::Points: {
        o["count"] = count;
        o["min"] = min;
        o["max"] = max;
        o["step"] = step;
        o["default"] = def;
        Json list = Json::array();
        for (const auto &q : points) list.push_back(Json::array({q[0], q[1]}));
        o["points"] = list;
        if (!balls.empty()) o["balls"] = ballsToJson(balls);
        break;
    }
    case Kind::Multi: {
        o["count"] = count;
        o["min"] = min;
        o["max"] = max;
        o["step"] = step;
        o["default"] = def;
        o["values"] = multi;
        break;
    }
    case Kind::Adsr:
        o["max"] = max;
        o["adsr"] = Json::array({adsr[0], adsr[1], adsr[2], adsr[3]});
        break;
    case Kind::Text: o["text"] = text; break;
    }
    return dumpText(o);
}

std::string Control::wireJson() const
{
    Json o{{"id", idText(id)}, {"name", name}, {"key", key}, {"kind", kindKey(kind)}};
    if (group) o["group"] = idText(group);
    o["span"] = span;
    if ((bound() || physTarget) && !boundLabel.empty()) o["dest"] = boundLabel;
    if (signal) o["signal"] = true;
    if (readOnly) o["ro"] = true;
    if (ownRange) o["ownRange"] = true;
    if (!targets.empty()) o["dest"] = std::to_string(targets.size()) + " target" + (targets.size() == 1 ? "" : "s");
    if (canReset) o["reset"] = true;
    if (!targets.empty()) {
        Json list = Json::array();
        for (const Target &t : targets)
            list.push_back(
                Json{{"path", t.path}, {"label", t.label}, {"min", t.outMin}, {"max", t.outMax}, {"curve", t.curve}, {"axis", t.axis}});
        o["targets"] = list;
        if (feedback >= 0) o["feedback"] = feedback;
    }
    if (!widget.empty()) o["widget"] = widget;
    if (!accent.empty()) o["accent"] = accent;
    if (curve != 1) o["curve"] = curve;
    if (!filters.empty()) o["filters"] = filtersJson(filters);
    if (physical()) o["physics"] = jsonbound::parseBounded(physics.toJson());
    if (gw > 0 && gh > 0) o["layout"] = Json{{"x", gx}, {"y", gy}, {"w", gw}, {"h", gh}};
    switch (kind) {
    case Kind::Group: o["columns"] = columns; break;
    case Kind::Points: {
        o["count"] = count;
        o["min"] = min;
        o["max"] = max;
        Json list = Json::array();
        for (const auto &q : points) list.push_back(Json::array({q[0], q[1]}));
        o["points"] = list;
        if (!balls.empty()) o["balls"] = ballsToJson(balls);
        break;
    }
    case Kind::Multi:
        o["count"] = count;
        o["min"] = min;
        o["max"] = max;
        o["step"] = step;
        o["values"] = multi;
        break;
    case Kind::Adsr:
        o["max"] = max;
        o["adsr"] = Json::array({adsr[0], adsr[1], adsr[2], adsr[3]});
        break;
    case Kind::Pad:
        o["min"] = min;
        o["max"] = max;
        o["x"] = value;
        o["y"] = value2;
        break;
    case Kind::Slider:
        o["min"] = min;
        o["max"] = max;
        o["step"] = step;
        o["unit"] = unit;
        o["value"] = value;
        break;
    case Kind::Choice:
        o["choices"] = choices;
        o["value"] = value;
        break;
    case Kind::Toggle:
    case Kind::Button: o["value"] = value; break;
    case Kind::Color: o["rgb"] = Json::array({rgb[0], rgb[1], rgb[2]}); break;
    case Kind::Text: o["value"] = text; break;
    }
    return dumpText(o);
}

void Control::applyProps(std::string_view json)
{
    const Json p = parseObject(json);
    const auto number = [&](const char *field, double &into) {
        const auto it = p.find(field);
        if (it != p.end() && it->is_number() && std::isfinite(it->get<double>())) into = it->get<double>();
    };
    if (const auto it = p.find("name"); it != p.end() && it->is_string()) name = left(it->get<std::string>(), 60);
    if (p.contains("widget")) widget = cleanWidget(jsonread::text(p, "widget"));
    if (p.contains("accent")) accent = cleanAccent(jsonread::text(p, "accent"));
    if (const auto it = p.find("filters"); it != p.end() && it->is_array() && (kind == Kind::Slider || kind == Kind::Toggle))
        filters = cleanFilters(filtersOf(*it));
    if (const auto it = p.find("physics"); physical() && it != p.end() && it->is_object()) physics.apply(dumpText(*it));
    const auto targetsIt = p.find("targets");
    const bool targetsGiven = targetsIt != p.end() && targetsIt->is_array();
    if (!targets.empty() && targetsGiven) { // by position: its range, its curve, its axis; one that is left out is removed
        std::vector<Target> next;
        std::vector<int> kept; // the positions they had
        for (const Json &t : *targetsIt) {
            const int i = jsonread::integer(jsonread::member(t, "i"), -1);
            if (i < 0 || static_cast<std::size_t>(i) >= targets.size()) continue;
            Target n = targets[static_cast<std::size_t>(i)];
            const auto num = [&](const char *field, double lo, double hi, double &into) {
                const Json &v = jsonread::member(t, field);
                if (v.is_number() && std::isfinite(v.get<double>())) into = std::clamp(v.get<double>(), lo, hi);
            };
            num("min", -1e9, 1e9, n.outMin);
            num("max", -1e9, 1e9, n.outMax);
            num("curve", 0.1, 10, n.curve);
            if (jsonread::member(t, "axis").is_number()) n.axis = jsonread::integer(jsonread::member(t, "axis"), 0) == 1 ? 1 : 0;
            next.push_back(std::move(n));
            kept.push_back(i);
        }
        const int was = jsonread::member(p, "feedback").is_number() ? jsonread::integer(p, "feedback", -1)
                                                                    : feedback; // as the targets were numbered before
        int fb = -1;
        for (std::size_t k = 0; k < kept.size(); ++k)
            if (kept[k] == was) fb = static_cast<int>(k);
        targets = std::move(next);
        feedback = fb; // the same target, wherever it is now (-1: it was removed)
    }
    if (jsonread::member(p, "feedback").is_number() && !targetsGiven && !targets.empty()) {
        const int f = jsonread::integer(p, "feedback", -1);
        feedback = f >= 0 && static_cast<std::size_t>(f) < targets.size() ? f : -1;
    }
    if (kind == Kind::Adsr) {
        number("max", max);
        max = std::clamp(max, 0.1, 60.0);
    }
    if (kind == Kind::Multi) {
        double n = count;
        number("count", n);
        count = std::clamp(static_cast<int>(n), 2, kMultiMax);
    }
    if (const auto it = p.find("balls");
        kind == Kind::Points && it != p.end() && it->is_array()) { // the balls, as the page has them: a new one is a copy of the last
        std::vector<Ball> next;
        for (std::size_t i = 0; i < it->size() && i < static_cast<std::size_t>(kPointsMax); ++i) {
            Ball b = i < balls.size() ? balls[i] : (balls.empty() ? Ball{} : balls.back());
            if (i >= balls.size()) {
                b.px.clear(), b.py.clear(), b.name.clear();
                if (balls.empty()) b.minX = b.minY = min, b.maxX = b.maxY = max;
            }
            b.apply(dumpText((*it)[i]));
            next.push_back(b);
        }
        if (!next.empty()) {
            balls = next;
            count = static_cast<int>(balls.size());
        }
    }
    if (kind == Kind::Points) {
        double n = count;
        number("count", n);
        count = std::clamp(static_cast<int>(n), 1, kPointsMax);
        number("min", min);
        number("max", max);
        if (!(max > min)) max = min + 1;
    }
    if (kind == Kind::Slider || kind == Kind::Multi) {
        if (kind == Kind::Slider && !boundParam.empty() && (p.contains("min") || p.contains("max") || p.contains("step")))
            ownRange = true; // its range is its own from now on
        if (const auto it = p.find("ownRange"); it != p.end() && it->is_boolean())
            ownRange = it->get<bool>(); // false: the parameter's again
        number("min", min);
        number("max", max);
        number("step", step);
        number("default", def);
        if (const auto it = p.find("unit"); it != p.end() && it->is_string()) unit = left(it->get<std::string>(), 8);
        number("curve", curve);
        curve = std::clamp(curve, 0.1, 10.0);
        step = std::clamp(step, 1e-6, std::max(1e-6, std::abs(max - min)));
    }
}

Control Control::fromJson(std::string_view json)
{
    const Json o = parseObject(json);
    Control c;
    c.id = idOf(o, "id");
    c.name = o.contains("name") && o["name"].is_string() ? o["name"].get<std::string>() : std::string("Control");
    c.key = jsonread::text(o, "key");
    c.kind = kindFromKey(jsonread::text(o, "kind"));
    c.group = idOf(o, "group");
    c.span = std::clamp(jsonread::integer(o, "span", 1), 1, 4);
    c.signal = jsonread::boolean(o, "signal", false);
    c.readOnly = jsonread::boolean(o, "readonly", false);
    c.ownRange = jsonread::boolean(o, "ownRange", false);
    const Json &b = jsonread::objectOf(jsonread::member(o, "bind"));
    if (!jsonread::text(b, "param").empty() || (c.kind == Kind::Points && b.contains("scope"))) {
        c.boundScope = idOf(b, "scope");
        c.boundParam = jsonread::text(b, "param");
        c.boundParam2 = jsonread::text(b, "param2");
        c.boundLabel = left(jsonread::text(b, "label"), 160);
    }
    for (const Json &t : jsonread::arrayOf(o, "targets")) {
        if (c.targets.size() >= static_cast<std::size_t>(kTargetsMax) || jsonread::text(t, "path").empty()) continue;
        Target n;
        n.scope = idOf(t, "scope");
        n.path = jsonread::text(t, "path");
        n.outMin = numberAt(t, "min", 0);
        n.outMax = numberAt(t, "max", 1);
        n.curve = std::clamp(numberAt(t, "curve", 1), 0.1, 10.0);
        n.axis = jsonread::integer(t, "axis", 0) == 1 ? 1 : 0;
        c.targets.push_back(std::move(n));
    }
    if (const int f = jsonread::integer(o, "feedback", -1); f >= 0 && static_cast<std::size_t>(f) < c.targets.size()) c.feedback = f;
    if (const Json &po = jsonread::objectOf(jsonread::member(o, "physicsOf")); !po.empty()) {
        c.physTarget = idOf(po, "id");
        c.physKey = left(jsonread::text(po, "key"), 24);
        c.boundLabel = jsonread::text(o, "boundLabel");
    }
    c.widget = cleanWidget(jsonread::text(o, "widget"));
    c.accent = cleanAccent(jsonread::text(o, "accent"));
    if (c.kind == Kind::Slider || c.kind == Kind::Toggle) c.filters = cleanFilters(filtersOf(jsonread::member(o, "filters")));
    c.curve = std::clamp(numberAt(o, "curve", 1), 0.1, 10.0);
    if (const Json &ph = jsonread::objectOf(jsonread::member(o, "physics")); !ph.empty()) c.physics.apply(dumpText(ph));
    if (const Json &l = jsonread::objectOf(jsonread::member(o, "layout"));
        jsonread::integer(l, "w", 0) > 0 && jsonread::integer(l, "h", 0) > 0) {
        c.gw = std::clamp(jsonread::integer(l, "w", 0), 1, kGridColumns);
        c.gh = std::clamp(jsonread::integer(l, "h", 0), 1, kGridRowsMax);
        c.gx = std::clamp(jsonread::integer(l, "x", 0), 0, kGridColumns - c.gw);
        c.gy = std::clamp(jsonread::integer(l, "y", 0), 0, kGridRowsMax);
    }
    const auto range = [&] {
        c.min = numberAt(o, "min", 0);
        c.max = numberAt(o, "max", 1);
        if (c.max <= c.min) c.max = c.min + 1;
        c.step = std::clamp(numberAt(o, "step", 0.01), 1e-6, std::max(1e-6, c.max - c.min));
    };
    switch (c.kind) {
    case Kind::Group: c.columns = std::clamp(jsonread::integer(o, "columns", 2), 1, 4); break;
    case Kind::Pad:
        range();
        c.def = std::clamp(numberAt(o, "default", c.min), c.min, c.max);
        c.value = std::clamp(numberAt(o, "x", c.def), c.min, c.max);
        c.value2 = std::clamp(numberAt(o, "y", c.def), c.min, c.max);
        break;
    case Kind::Slider:
        range();
        c.unit = jsonread::text(o, "unit");
        c.def = std::clamp(numberAt(o, "default", c.min), c.min, c.max);
        c.value = std::clamp(numberAt(o, "value", c.def), c.min, c.max);
        break;
    case Kind::Toggle: c.value = jsonread::boolean(o, "value", false) ? 1.0 : 0.0; break;
    case Kind::Button: break;
    case Kind::Points: {
        c.count = std::clamp(jsonread::integer(o, "count", 3), 1, kPointsMax);
        range();
        c.def = std::clamp(numberAt(o, "default", (c.min + c.max) / 2), c.min, c.max);
        const Json &a = jsonread::arrayOf(o, "points");
        c.points.assign(static_cast<std::size_t>(c.count), {c.def, c.def});
        const Json &bl = jsonread::arrayOf(o, "balls");
        for (std::size_t i = 0; i < static_cast<std::size_t>(c.count) && i < bl.size(); ++i) {
            Ball ball;
            ball.minX = ball.minY = c.min, ball.maxX = ball.maxY = c.max;
            ball.apply(dumpText(bl[i]));
            c.balls.push_back(ball);
        }
        if (!c.balls.empty()) c.balls.resize(static_cast<std::size_t>(c.count), c.balls.back());
        for (std::size_t i = 0; i < static_cast<std::size_t>(c.count); ++i) {
            const Json &q = i < a.size() ? a[i] : jsonread::member(o, "");
            const auto r = c.pointRange(i);
            const double x = q.is_array() && q.size() > 0 ? jsonread::numberOf(q[0], (r[0] + r[1]) / 2) : (r[0] + r[1]) / 2;
            const double y = q.is_array() && q.size() > 1 ? jsonread::numberOf(q[1], (r[2] + r[3]) / 2) : (r[2] + r[3]) / 2;
            c.points[i] = {std::clamp(finite(x, c.def), r[0], r[1]), std::clamp(finite(y, c.def), r[2], r[3])};
        }
        break;
    }
    case Kind::Multi: {
        c.count = std::clamp(jsonread::integer(o, "count", 8), 2, kMultiMax);
        range();
        c.def = std::clamp(numberAt(o, "default", c.min), c.min, c.max);
        const Json &a = jsonread::arrayOf(o, "values");
        c.multi.assign(static_cast<std::size_t>(c.count), c.def);
        for (std::size_t i = 0; i < static_cast<std::size_t>(c.count) && i < a.size(); ++i)
            c.multi[i] = std::clamp(jsonread::numberOf(a[i], c.def), c.min, c.max);
        break;
    }
    case Kind::Adsr: {
        c.min = 0;
        c.max = std::clamp(numberAt(o, "max", 2), 0.1, 60.0);
        const Json &a = jsonread::arrayOf(o, "adsr");
        static const double fallback[4] = {0.05, 0.2, 0.7, 0.4};
        for (std::size_t i = 0; i < 4; ++i)
            c.adsr[i] = std::clamp(i < a.size() ? jsonread::numberOf(a[i], fallback[i]) : fallback[i], 0.0, i == 2 ? 1.0 : c.max);
        break;
    }
    case Kind::Choice:
        for (const Json &v : jsonread::arrayOf(o, "choices")) c.choices.push_back(v.is_string() ? v.get<std::string>() : std::string());
        if (c.choices.empty()) c.choices = {"A", "B"};
        c.value = std::clamp(static_cast<double>(jsonread::integer(o, "value", 0)), 0.0, static_cast<double>(c.choices.size() - 1));
        break;
    case Kind::Color: {
        const Json &a = jsonread::arrayOf(o, "rgb");
        for (std::size_t i = 0; i < 3; ++i) c.rgb[i] = std::clamp(i < a.size() ? jsonread::numberOf(a[i], 1) : 1.0, 0.0, 1.0);
        break;
    }
    case Kind::Text: c.text = left(jsonread::text(o, "text"), static_cast<std::size_t>(kTextMax)); break;
    }
    return c;
}

} // namespace pxs::core::controls
