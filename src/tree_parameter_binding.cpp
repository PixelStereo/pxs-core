#include <pxs/core/tree/parameter.h>
#include <pxs/core/tree/model.h>
#include <algorithm>
#include <cmath>

namespace pxs::core::tree {
namespace {
std::string lowerAscii(std::string s)
{
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

// An OSC argument as the value of a parameter; Nil (with `fits` false) when it does not fit
Value fromArgument(const ParamInfo &info, const Value &arg, bool &fits)
{
    fits = true;
    switch (info.type) {
    case ParamInfo::Type::Float:
        if (const auto n = arg.number()) return Value(*n);
        break;
    case ParamInfo::Type::Int:
        if (const auto n = arg.number(); n && std::isfinite(*n)) return Value(static_cast<std::int64_t>(std::llround(std::clamp(*n, -1e18, 1e18))));
        break;
    case ParamInfo::Type::Bool:
        if (arg.is<std::string>()) break; // a text is no switch
        return Value(arg.number().value_or(0.0) != 0 || arg.truthy());
    case ParamInfo::Type::Choice:
        if (const auto *text = arg.get<std::string>()) {
            const std::string key = lowerAscii(*text);
            if (std::find(info.choices.begin(), info.choices.end(), key) != info.choices.end()) return Value(key);
            break;
        }
        if (const auto n = arg.number(); n && std::isfinite(*n)) { // by its place among the keys
            const double k = std::round(*n);
            if (k >= 0 && k < double(info.choices.size()) && !info.choices[std::size_t(k)].empty()) return Value(info.choices[std::size_t(k)]);
        }
        break;
    case ParamInfo::Type::Text: return Value(arg.text());
    case ParamInfo::Type::Trigger: return Value(true);
    }
    fits = false;
    return {};
}

} // namespace

std::string oscType(const ParamInfo &info)
{
    switch (info.type) {
    case ParamInfo::Type::Float: return "f";
    case ParamInfo::Type::Int: return "i";
    case ParamInfo::Type::Bool: return "T";
    case ParamInfo::Type::Choice:
    case ParamInfo::Type::Text: return "s";
    case ParamInfo::Type::Trigger: return "N";
    }
    return {};
}

Node &Tree::add(const std::string &path, std::unique_ptr<Parameter> parameter)
{
    auto update = beginUpdate();
    Node &node = add(path);
    metadataChanged(node.path());
    node.clearBinding();
    Parameter *p = parameter.get();
    node.m_owner = std::move(parameter);
    node.m_animationAllowed = [p] { return p->info().animatable; };
    const ParamInfo info = p->info();
    // A parameter has a value that can be read. What nobody can read back (a trigger, a setter without getter) is a message.
    const bool readable = info.type != ParamInfo::Type::Trigger && (info.access & ParamInfo::Read);
    node.m_kind = readable ? Kind::Parameter : Kind::Action;
    node.label = info.name();
    if (info.type != ParamInfo::Type::Trigger && !info.defaultValue.isNil()) node.reset = [p] { return p->reset(); };
    node.type = oscType(info);
    node.access = info.access;
    if (info.isNumber() && !info.unbounded) {
        node.range = {ArgRange{Value(info.min), Value(info.max), {}, {}}};
        if (info.access & ParamInfo::Write) node.clip = "both"; // a write is kept within the limits
    }
    // What it is: said, or its place among the components of a color or a point
    std::string extended = info.extendedType;
    if (extended.empty() && info.colorComponent >= 0 && info.colorComponent < 4) extended = std::string("color.rgb.") + "rgba"[info.colorComponent];
    if (extended.empty() && info.pointComponent >= 0 && info.pointComponent < 2) extended = std::string("position.cartesian.") + "xy"[info.pointComponent];
    if (!extended.empty()) node.extendedType = {extended};
    if (!info.unit.empty()) node.unit = {info.unit};
    if (readable && !info.defaultValue.isNil()) node.defaultValue = [p] { return ValueList{p->info().defaultValue}; };
    if (info.type == ParamInfo::Type::Choice) {
        ArgRange keys;
        for (const std::string &key : info.choices) keys.vals.emplace_back(key);
        node.range = {keys};
    }
    if (!readable) node.get = nullptr;
    else node.get = [p] { return ValueList{p->value()}; };
    node.set = [p](const ValueList &args) {
        const ParamInfo now = p->info();
        bool fits = false;
        const Value v = fromArgument(now, args.empty() ? Value() : args.front(), fits);
        if (!fits) return false;
        return p->setValue(v);
    };
    return node;
}


} // namespace pxs::core::tree
