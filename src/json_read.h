// Inside pxs-core only: reading a member of a JSON document the way every format of the library does. What is not of the type asked, or
// is missing, gives the default: a document is read whole or not at all, never refused for one wrong member (limits excepted, which the
// readers check themselves).
#pragma once

#include <nlohmann/json.hpp>

#include <cmath>
#include <limits>
#include <string>

namespace pxs::core::jsonread {

using Json = nlohmann::json;

inline std::string text(const Json &o, const char *k)
{
    const auto it = o.find(k);
    return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
}

inline bool boolean(const Json &o, const char *k, bool def)
{
    const auto it = o.find(k);
    return it != o.end() && it->is_boolean() ? it->get<bool>() : def;
}

inline double number(const Json &o, const char *k, double def)
{
    const auto it = o.find(k);
    return it != o.end() && it->is_number() ? it->get<double>() : def;
}

inline double finite(double v, double def) { return std::isfinite(v) ? v : def; }
inline double numberOf(const Json &v, double def) { return v.is_number() ? finite(v.get<double>(), def) : def; }

// A whole number within int's range; else the default
inline int integer(const Json &v, int def)
{
    if (!v.is_number()) return def;
    const double d = v.get<double>();
    if (!std::isfinite(d) || d != std::floor(d) || d < double(std::numeric_limits<int>::min()) || d > double(std::numeric_limits<int>::max()))
        return def;
    return int(d);
}
inline int integer(const Json &o, const char *k, int def)
{
    const auto it = o.find(k);
    return it == o.end() ? def : integer(*it, def);
}

inline const Json &member(const Json &o, const char *k)
{
    static const Json null;
    const auto it = o.find(k);
    return it == o.end() ? null : *it;
}
inline const Json &arrayOf(const Json &o, const char *k)
{
    static const Json empty = Json::array();
    const Json &v = member(o, k);
    return v.is_array() ? v : empty;
}
inline const Json &objectOf(const Json &v)
{
    static const Json empty = Json::object();
    return v.is_object() ? v : empty;
}

} // namespace pxs::core::jsonread
