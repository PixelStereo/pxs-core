#include <pxs/core/oscquery/description.h>

#include "tree_value_json.h"
#include "json_bounded.h"

namespace pxs::core::oscquery {
using namespace tree;
namespace {
using tree::json_detail::Json;
using tree::json_detail::numberJson;
using tree::json_detail::scalar;
using tree::json_detail::valuesJsonOf;

std::size_t scalarCount(const std::string &type)
{
    std::size_t n = 0;
    for (char t : type)
        if (t != '[' && t != ']') ++n;
    return n;
}

Json rangeEntry(const ArgRange &r)
{
    if (!r.items.empty()) { // an array's: a nested array of ranges
        Json a = Json::array();
        for (const ArgRange &item : r.items) a.push_back(rangeEntry(item));
        return a;
    }
    Json o = Json::object();
    if (r.min) o["MIN"] = numberJson(r.min->number().value_or(0.0));
    if (r.max) o["MAX"] = numberJson(r.max->number().value_or(0.0));
    if (!r.vals.empty()) {
        Json vals = Json::array();
        for (const Value &v : r.vals) vals.push_back(v.text());
        o["VALS"] = vals;
    }
    return o;
}

Json describe(const Node &n, bool contents)
{
    Json o = Json::object();
    o["FULL_PATH"] = n.path();
    o["ACCESS"] = n.access;
    if (!n.description.empty()) o["DESCRIPTION"] = n.description;
    if (n.locked) o["PXS_LOCKED"] = true;
    if (!n.type.empty()) {
        o["TYPE"] = n.type;
        if ((n.access & 1) && n.get) {
            const ValueList v = n.get();
            if (!v.empty()) o["VALUE"] = valuesJsonOf(n.type, v);
        }
        if (n.step) o["STEP_SIZE"] = *n.step;
        if (!n.range.empty()) {
            Json r = Json::array();
            for (const ArgRange &entry : n.range) r.push_back(rangeEntry(entry));
            o["RANGE"] = r;
        }
        if (!n.clip.empty()) {
            Json c = Json::array();
            for (std::size_t k = 0; k < scalarCount(n.type); ++k) c.push_back(n.clip);
            o["CLIPMODE"] = c;
        }
        const std::size_t arguments = scalarCount(n.type);
        const auto perArgument = [&](const std::vector<std::string> &names) {
            Json a = Json::array();
            for (std::size_t k = 0; k < arguments; ++k) a.push_back(k < names.size() && !names[k].empty() ? Json(names[k]) : Json(nullptr));
            return a;
        };
        if (!n.extendedType.empty()) o["EXTENDED_TYPE"] = perArgument(n.extendedType);
        if (!n.unit.empty()) o["UNIT"] = perArgument(n.unit);
        if (n.defaultValue) {
            const ValueList d = n.defaultValue();
            if (!d.empty()) o["DEFAULT_VALUE"] = valuesJsonOf(n.type, d);
        }
    }
    if (!n.tags.empty()) o["TAGS"] = n.tags;
    for (const auto &entry : n.attributes) {
        const std::optional<std::string> text = entry.second();
        if (!text) continue;
        Json v = jsonbound::parseBounded(*text);
        if (v.is_discarded() || v.is_null()) continue; // a value that is not JSON, or null: no value
        o[entry.first] = std::move(v);
    }
    if ((n.isContainer() || n.hasListedChildren()) && contents) { // a container always has CONTENTS (even empty), a value only when it holds nodes
        Json children = Json::object();
        for (const auto &entry : n.children())
            if (!entry.second->attached) children[entry.first] = describe(*entry.second, true);
        o["CONTENTS"] = children;
    }
    return o;
}

std::string upperAscii(std::string s)
{
    for (char &c : s)
        if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    return s;
}

} // namespace

std::string describeJson(const Tree &tree, const std::string &path)
{
    const Node *n = tree.find(path);
    return n ? describe(*n, true).dump(-1, ' ', false, Json::error_handler_t::replace) : "{}";
}

bool describeNode(const Tree &tree, const std::string &path, RemoteNode *out)
{
    const std::string json = describeJson(tree, path);
    if (json == "{}") return false;
    RemoteTree remote; // the node is the root of its own answer, its address the one asked
    if (!remote.load(json)) return false;
    *out = remote.root();
    out->path = path;
    const auto slash = path.rfind('/');
    out->name = slash == std::string::npos ? path : path.substr(slash + 1);
    return true;
}

bool attributeJson(const Tree &tree, const std::string &path, const std::string &name, std::string &out)
{
    const Node *n = tree.find(path);
    if (!n) return false;
    const std::string key = upperAscii(name);
    const Json node = describe(*n, key == "CONTENTS"); // the subtree only when it is the one asked for
    Json result = Json::object();
    if (node.contains(key)) result[key] = node[key];
    out = result.dump(-1, ' ', false, Json::error_handler_t::replace);
    return true;
}

std::string valueJson(char tag, const Value &value) { return scalar(tag, value).dump(-1, ' ', false, Json::error_handler_t::replace); }

std::string valuesJson(const std::string &type, const ValueList &values) { return valuesJsonOf(type, values).dump(-1, ' ', false, Json::error_handler_t::replace); }

const std::vector<Attribute> &attributes()
{
    static const std::vector<Attribute> all = {
        {"FULL_PATH", true, "required"},
        {"CONTENTS", true, "required for a container"},
        {"TYPE", true, "required for a parameter"},
        {"ACCESS", true, "required for a parameter"},
        {"VALUE", true, "required when readable"},
        {"STEP_SIZE", true, "numeric control increment"},
        {"RANGE", true, "required here for a numeric parameter"},
        {"DESCRIPTION", true, "optional"},
        {"TAGS", true, "optional"},
        {"EXTENDED_TYPE", true, "optional"},
        {"UNIT", true, "optional"},
        {"CLIPMODE", true, "optional"},
        {"CRITICAL", false, "optional, to do: Node::critical is declared, not served"},
        {"HTML", false, "optional, to do: Node::html is declared, not served"},
        {"OVERLOADS", false, "optional, to do: Node::overloads is declared, not served"},
        {"DEFAULT_VALUE", true, "pxs: required here for a writable numeric parameter, a reset is writing it"},
        {"PXS_LOCKED", true, "pxs"},
    };
    return all;
}

std::string defaultExtensionsJson()
{
    Json o = Json::object();
    for (const char *name : {"ACCESS", "VALUE", "RANGE", "STEP_SIZE", "DESCRIPTION", "CLIPMODE", "PXS_LOCKED", "TAGS", "EXTENDED_TYPE", "UNIT", "DEFAULT_VALUE"})
        o[name] = true;
    return o.dump(-1, ' ', false, Json::error_handler_t::replace);
}

std::string hostInfoJson(const std::string &name, int oscPort, const std::string &extensionsJson, const std::string &moreJson)
{
    Json o = Json::object();
    o["NAME"] = name;
    o["OSC_PORT"] = oscPort;
    o["OSC_TRANSPORT"] = "UDP";
    Json ext = Json::parse(extensionsJson, nullptr, false);
    o["EXTENSIONS"] = ext.is_object() ? ext : Json::object();
    const Json more = Json::parse(moreJson, nullptr, false);
    if (more.is_object())
        for (auto it = more.begin(); it != more.end(); ++it) o[it.key()] = it.value();
    return o.dump(-1, ' ', false, Json::error_handler_t::replace);
}

} // namespace pxs::core::oscquery
