#pragma once
#include <pxs/core/tree/model.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdio>
#include <limits>

namespace pxs::core::tree::json_detail {

// std::map objects: the keys come out in alphabetical order. Text is dumped with "replace": a string that is not valid UTF-8 (an OSC
// string from the network, a name) comes out with U+FFFD in its place, where the default would throw.
using Json = nlohmann::json;

inline std::int64_t wholeNumber(const Value &v)
{
    const auto n = v.number();
    if (!n || std::isnan(*n)) return 0;
    const double r = std::round(*n);
    if (r <= -9223372036854775808.0) return std::numeric_limits<std::int64_t>::min();
    if (r >= 9223372036854774784.0) return std::numeric_limits<std::int64_t>::max();
    return static_cast<std::int64_t>(r);
}

// A value as the number it is, JSON having no infinity or not-a-number
inline Json numberJson(double d) { return std::isfinite(d) ? Json(d) : Json(0.0); }

// One OSC argument as OSCQuery writes it (the table of the proposal): numbers, strings, a colour as #RRGGBBAA, a switch as a
// boolean, nothing for what has no value (N I) or no description (blob, MIDI)
inline Json scalar(char t, const Value &v)
{
    if (t == 'T' || t == 'F') return Json(v.truthy());
    if (t == 'i' || t == 'h') return Json(wholeNumber(v));
    if (t == 's' || t == 'S' || t == 'c') return Json(v.text());
    if (t == 'r') {
        char buf[16];
        std::snprintf(buf, sizeof buf, "#%08X", static_cast<unsigned>(static_cast<std::uint32_t>(wholeNumber(v))));
        return Json(std::string(buf));
    }
    if (t == 'N' || t == 'I' || t == 'b' || t == 'm') return Json(nullptr);
    return numberJson(v.number().value_or(0.0));
}

inline Json valuesOf(const std::string &type, const ValueList &args, std::size_t &at, std::size_t &used, bool nested)
{
    Json out = Json::array();
    while (at < type.size()) {
        const char t = type[at++];
        if (t == ']') {
            if (nested) break;
            continue;
        }
        if (t == '[') {
            out.push_back(valuesOf(type, args, at, used, true));
        } else {
            out.push_back(scalar(t, used < args.size() ? args[used] : Value()));
            ++used;
        }
    }
    return out;
}

inline Json valuesJsonOf(const std::string &type, const ValueList &args)
{
    std::size_t at = 0, used = 0;
    return valuesOf(type, args, at, used, false);
}

} // namespace pxs::core::tree::json_detail
