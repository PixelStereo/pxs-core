#include <pxs/core/oscquery/description.h>
#include <pxs/core/oscquery/remote.h>

#include "json_bounded.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <utility>

namespace pxs::core::oscquery {
using namespace tree;

namespace {

using Json = nlohmann::json;

constexpr std::size_t kMaxShared = 64;

// The arguments of a type tag string (the brackets of an array not counted)
std::size_t argumentCount(const std::string &type)
{
    std::size_t n = 0;
    for (char c : type)
        if (c != '[' && c != ']') ++n;
    return n;
}

// VALUE, RANGE, UNIT, EXTENDED_TYPE and CLIPMODE hold one entry per argument; the proposal lets a device write a single value instead of an
// array when every argument shares it (a null stands for "none" in an array)
std::vector<Json> perArgument(const Json &o, const char *key, std::size_t arguments)
{
    std::vector<Json> out;
    const auto it = o.find(key);
    if (it == o.end() || it->is_null()) return out;
    if (it->is_array()) {
        for (const Json &e : *it) out.push_back(e);
        return out;
    }
    // TYPE is as long as the device says: so many copies and no more, its memory is not ours to multiply
    for (std::size_t k = 0; k < std::clamp<std::size_t>(arguments, 1, kMaxShared); ++k) out.push_back(*it);
    return out;
}

std::vector<std::string> strings(const Json &o, const char *key, std::size_t arguments)
{
    std::vector<std::string> out;
    for (const Json &e : perArgument(o, key, arguments)) out.push_back(e.is_string() ? e.get<std::string>() : std::string());
    return out;
}

// A JSON value as the value it describes: a number, a string, a switch; nested arrays flattened as the type tags have them; nothing for the rest
void flatten(const Json &v, ValueList &out)
{
    if (v.is_array()) {
        for (const Json &e : v) flatten(e, out);
    } else if (v.is_boolean()) {
        out.emplace_back(v.get<bool>());
    } else if (v.is_number()) {
        out.emplace_back(v.get<double>());
    } else if (v.is_string()) {
        out.emplace_back(v.get<std::string>());
    } else {
        out.emplace_back();
    }
}

ValueList valuesOf(const std::vector<Json> &entries)
{
    ValueList out;
    for (const Json &e : entries) flatten(e, out);
    return out;
}

ArgRange rangeOf(const Json &e)
{
    ArgRange r;
    if (e.is_array()) { // an array's: a nested array of ranges
        for (const Json &item : e) r.items.push_back(rangeOf(item));
        return r;
    }
    if (!e.is_object()) return r;
    if (e.contains("MIN") && e["MIN"].is_number()) r.min = Value(e["MIN"].get<double>());
    if (e.contains("MAX") && e["MAX"].is_number()) r.max = Value(e["MAX"].get<double>());
    if (e.contains("VALS") && e["VALS"].is_array()) {
        for (const Json &v : e["VALS"]) {
            if (v.is_string()) r.vals.emplace_back(v.get<std::string>());
            else if (v.is_number()) r.vals.emplace_back(v.get<double>());
            else if (v.is_boolean()) r.vals.emplace_back(v.get<bool>());
        }
    }
    return r;
}

bool parse(const Json &o, const std::string &name, RemoteNode *out, int depth)
{
    if (depth > 64 || !o.is_object()) return false;
    const auto text = [&o](const char *key) {
        const auto it = o.find(key);
        return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    out->name = name;
    out->path = text("FULL_PATH");
    out->type = text("TYPE");
    out->description = text("DESCRIPTION");
    const auto acc = o.find("ACCESS");
    // a number of any size or shape (3.7, 1e300): kept within 0..3, never converted blindly
    out->access = acc != o.end() && acc->is_number() ? int(std::clamp(std::trunc(acc->get<double>()), 0.0, 3.0)) : 0;
    // A node with no value is not a parameter: one that is written is a message, one that is read is a signal
    if (!o.contains("CONTENTS") && !o.contains("VALUE") && !out->type.empty())
        out->kind = out->access == 2 ? "action" : out->access == 1 ? "signal" : "";
    const std::size_t arguments = argumentCount(out->type);
    for (const Json &e : perArgument(o, "RANGE", arguments)) out->range.push_back(rangeOf(e));
    out->value = valuesOf(perArgument(o, "VALUE", arguments));
    out->defaultValue = valuesOf(perArgument(o, "DEFAULT_VALUE", arguments));
    out->extendedType = strings(o, "EXTENDED_TYPE", arguments);
    if (const auto step = o.find("STEP_SIZE"); step != o.end() && step->is_number()) {
        const double increment = step->get<double>();
        if (increment > 0 && std::isfinite(increment)) out->step = increment;
    }
    out->locked = o.contains("PXS_LOCKED") && o["PXS_LOCKED"] == true;
    out->clip = strings(o, "CLIPMODE", arguments);
    out->unit = strings(o, "UNIT", arguments);
    const auto tags = o.find("TAGS");
    if (tags != o.end() && tags->is_array())
        for (const Json &t : *tags) out->tags.push_back(t.is_string() ? t.get<std::string>() : std::string());
    const auto contents = o.find("CONTENTS");
    if (contents != o.end() && contents->is_object()) {
        for (auto it = contents->begin(); it != contents->end(); ++it) {
            if (!it.value().is_object()) continue;
            RemoteNode child;
            if (!parse(it.value(), it.key(), &child, depth + 1)) return false;
            if (child.path.empty()) child.path = (out->path == "/" ? std::string() : out->path) + '/' + it.key();
            out->children.emplace(it.key(), std::move(child));
        }
    }
    return true;
}

void collect(const RemoteNode &n, std::vector<std::string> &out)
{
    if (n.hasValue()) out.push_back(n.path);
    for (const auto &c : n.children) collect(c.second, out);
}

Json rangeJson(const ArgRange &r)
{
    Json o = Json::object();
    if (!r.items.empty()) {
        Json items = Json::array();
        for (const auto &item : r.items) items.push_back(rangeJson(item));
        return items;
    }
    if (r.min) o["MIN"] = r.min->number().value_or(0.0);
    if (r.max) o["MAX"] = r.max->number().value_or(0.0);
    if (!r.vals.empty()) {
        Json v = Json::array();
        for (const Value &x : r.vals) v.push_back(x.text());
        o["VALS"] = v;
    }
    return o;
}

void sign(const RemoteNode &n, std::string &out)
{
    out += n.path + '|' + n.type + '|' + std::to_string(n.access) + '|' + n.kind + '|';
    out += Json::array({n.description, n.step.value_or(0), n.locked, n.clip, n.unit, n.extendedType, n.tags}).dump();
    if (!n.defaultValue.empty()) out += valuesJson(n.type, n.defaultValue);
    for (const ArgRange &r : n.range) out += rangeJson(r).dump() + ',';
    out += '\n';
    for (const auto &c : n.children) sign(c.second, out);
}

std::string capitalised(std::string s)
{
    if (!s.empty()) s[0] = char(std::toupper(static_cast<unsigned char>(s[0])));
    return s;
}

const char *typeName(ParamInfo::Type t)
{
    switch (t) {
    case ParamInfo::Type::Float: return "float";
    case ParamInfo::Type::Int: return "int";
    case ParamInfo::Type::Bool: return "bool";
    case ParamInfo::Type::Choice: return "choice";
    case ParamInfo::Type::Text: return "text";
    case ParamInfo::Type::Vec2: return "vec2";
    case ParamInfo::Type::Vec3: return "vec3";
    case ParamInfo::Type::Vec4: return "vec4";
    case ParamInfo::Type::Trigger: return "trigger";
    }
    return "float";
}

} // namespace

bool RemoteNode::toParamInfo(ParamInfo *out) const
{
    if (type.size() != 1) return false;
    ParamInfo info;
    info.signal = kind == "signal";
    info.path = path;
    info.label = capitalised(name); // "level" -> "Level"
    info.access = info.signal ? int(ParamInfo::Read) : access ? access : int(ParamInfo::ReadWrite);
    info.stored = false;
    const char t = type[0];
    const ArgRange r = range.empty() ? ArgRange() : range[0];
    if (t == 'f' || t == 'd' || t == 'i' || t == 'h') {
        info.type = t == 'f' || t == 'd' ? ParamInfo::Type::Float : ParamInfo::Type::Int;
        const bool bounded = r.min && r.max && r.max->number().value_or(0.0) > r.min->number().value_or(0.0);
        info.min = bounded ? r.min->number().value_or(0.0) : 0;
        info.max = bounded ? r.max->number().value_or(1.0) : 1;
        info.lo = info.min;
        info.hi = info.max;
        info.unbounded = !bounded;
        info.step = step.value_or(info.type == ParamInfo::Type::Int ? 1 : (info.max - info.min) / 100.0);
        info.animatable = true;
    } else if (t == 'T' || t == 'F') {
        info.type = ParamInfo::Type::Bool;
    } else if (t == 's' || t == 'S') { // S: OSC 1.0's alternate string (a symbol)
        if (r.vals.empty()) {
            info.type = ParamInfo::Type::Text;
        } else {
            info.type = ParamInfo::Type::Choice;
            for (const Value &v : r.vals) info.choices.push_back(v.text());
        }
    } else if (isMomentaryAction(type, access)) {
        info.type = ParamInfo::Type::Trigger;
        info.action = true;
    } else if ((t == 'N' || t == 'I') && (access & ParamInfo::Read)) { // a message with no value that is only read: a signal, seen as each one comes
        info.type = ParamInfo::Type::Trigger;
        info.access = ParamInfo::Read;
    } else {
        return false;
    }
    // A reset is writing the DEFAULT_VALUE the device announces; with none announced there is nothing to reset to
    if (!defaultValue.empty()) info.defaultValue = defaultValue[0];
    if (!unit.empty()) info.unit = unit[0];
    if (!extendedType.empty()) info.extendedType = extendedType[0];
    // A channel of a colour published one node each ("…/r" said "color.rgb.r"): a view of it is a view of the whole colour
    for (int k = 0; k < 3; ++k) {
        const char letter = "rgb"[k];
        const std::string suffix = std::string("/") + letter;
        if (info.isNumber() && info.extendedType == std::string("color.rgb.") + letter && path.size() > suffix.size() &&
            path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0)
            info.colorComponent = k;
    }
    *out = std::move(info);
    return true;
}

bool RemoteTree::load(const std::string &json)
{
    const Json root = jsonbound::parseBounded(json);
    if (!root.is_object() || (!root.contains("FULL_PATH") && !root.contains("CONTENTS"))) return false;
    RemoteNode node;
    if (!parse(root, std::string(), &node, 0)) return false;
    if (node.path.empty()) node.path = "/";
    m_root = std::move(node);
    m_loaded = true;
    return true;
}

const RemoteNode *RemoteTree::find(const std::string &path) const
{
    const RemoteNode *n = &m_root;
    std::size_t i = 0;
    while (i < path.size()) {
        const std::size_t j = path.find('/', i);
        const std::string part = path.substr(i, j == std::string::npos ? std::string::npos : j - i);
        i = j == std::string::npos ? path.size() : j + 1;
        if (part.empty()) continue;
        const auto it = n->children.find(part);
        if (it == n->children.end()) return nullptr;
        n = &it->second;
    }
    return n;
}

bool RemoteTree::setValue(const std::string &path, ValueList value)
{
    RemoteNode *n = const_cast<RemoteNode *>(find(path));
    if (!n) return false;
    n->value = std::move(value);
    ++n->hits;
    return true;
}

std::optional<ValueList> valueAnswer(const std::string &json)
{
    const Json o = jsonbound::parseBounded(json);
    if (!o.is_object()) return std::nullopt;
    const auto value = o.find("VALUE");
    if (value == o.end() || !value->is_array() || value->empty()) return std::nullopt;
    ValueList list;
    flatten(*value, list);
    return list;
}

std::optional<ValueList> valuesFromJson(const std::string &json)
{
    const Json v = jsonbound::parseBounded(json);
    if (!v.is_array()) return std::nullopt;
    ValueList list;
    flatten(v, list);
    return list;
}

bool RemoteTree::setValueJson(const std::string &path, const std::string &valueJson)
{
    auto list = valuesFromJson(valueJson);
    return list && setValue(path, std::move(*list));
}

std::string RemoteTree::signature() const
{
    std::string out;
    sign(m_root, out);
    return out;
}

std::vector<std::string> RemoteTree::leaves() const
{
    std::vector<std::string> out;
    collect(m_root, out);
    return out;
}

std::string remoteNodeJson(const RemoteTree &tree, const std::string &path)
{
    const RemoteNode *n = tree.find(path);
    if (!n) return "{}";
    Json o = Json::object();
    o["path"] = n->path;
    o["name"] = n->name;
    o["type"] = n->type;
    o["access"] = n->access;
    o["kind"] = n->kind;
    if (n->step) o["step"] = *n->step;
    o["locked"] = n->locked;
    if (!n->range.empty()) {
        Json ranges = Json::array();
        for (const auto &r : n->range) ranges.push_back(rangeJson(r));
        o["range"] = std::move(ranges);
    }
    o["units"] = n->unit;
    o["clip"] = n->clip;
    o["extendedTypes"] = n->extendedType;
    o["tags"] = n->tags;
    o["description"] = n->description;
    o["hasValue"] = n->hasValue();
    o["container"] = n->isContainer();
    Json kids = Json::array();
    for (const auto &c : n->children) kids.push_back(c.first);
    o["children"] = kids;
    if (!n->value.empty()) o["value"] = Json::parse(valuesJson(n->type, n->value), nullptr, false);
    if (!n->defaultValue.empty()) o["default"] = Json::parse(valuesJson(n->type, n->defaultValue), nullptr, false);
    ParamInfo info;
    if (n->toParamInfo(&info)) {
        Json p = Json::object();
        p["type"] = typeName(info.type);
        p["label"] = info.label;
        p["access"] = info.access;
        p["min"] = info.min;
        p["max"] = info.max;
        p["lo"] = info.lo;
        p["hi"] = info.hi;
        p["step"] = info.step;
        p["unbounded"] = info.unbounded;
        p["signal"] = info.signal;
        p["action"] = info.action;
        p["unit"] = info.unit;
        p["extendedType"] = info.extendedType;
        Json choices = Json::array();
        for (const std::string &c : info.choices) choices.push_back(c);
        p["choices"] = choices;
        if (!info.defaultValue.isNil()) p["default"] = Json::parse(valueJson(n->type[0], info.defaultValue), nullptr, false);
        o["param"] = p;
    }
    return jsonbound::dump(o);
}

} // namespace pxs::core::oscquery
