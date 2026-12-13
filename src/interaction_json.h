#pragma once
// Inside pxs-core only: the interactions' JSON as nlohmann values, for the runner's documents. No public header includes this.
#include <pxs/core/interaction/graph.h>
#include <pxs/core/interaction/interaction.h>

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace pxs::core::interaction::json {

using Json = nlohmann::json;

// A parsed text within the limits (its nesting at most kMaxDepth, measured without recursion); nothing otherwise. Every text goes through
// it before it is read: copying and writing nlohmann's values recurse
std::optional<Json> parse(std::string_view text);
// As text, an invalid UTF-8 byte replaced rather than thrown
std::string dump(const Json &v);

Json write(const Interaction &it);
Json write(const Stage &s);
Json write(const Group &g);
Json write(const Graph &g);
// Read leniently (a value that is not of its type gives the default, every clamp is kept); false only past a limit (kMax… of interaction.h),
// leaving `out` as it was
bool read(const Json &o, Interaction *out, int depth = 0);
bool read(const Json &o, Stage *out);
bool read(const Json &o, Group *out);
// A graph: false also when it is not one (its version, its arrays) or does not compile (`error` says why)
bool read(const Json &o, Graph *out, std::string *error);

} // namespace pxs::core::interaction::json
