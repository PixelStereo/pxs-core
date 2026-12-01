#pragma once
// Inside pxs-core only: the interactions' JSON as nlohmann values, for the runner's documents. No public header includes this.
#include <pxs/core/interaction/graph.h>
#include <pxs/core/interaction/interaction.h>

#include <nlohmann/json.hpp>

#include <string>

namespace pxs::core::interaction::json {

using Json = nlohmann::json;

Json write(const Interaction &it);
Json write(const Stage &s);
Json write(const Group &g);
Json write(const Graph &g);
// Read as NyxMap reads them (what a value that is not of its type gives, every clamp); false only past a limit (kMax… of interaction.h),
// leaving `out` as it was
bool read(const Json &o, Interaction *out, int depth = 0);
bool read(const Json &o, Stage *out);
bool read(const Json &o, Group *out);
// A graph: false also when it is not one (its version, its arrays) or does not compile (`error` says why)
bool read(const Json &o, Graph *out, std::string *error);

} // namespace pxs::core::interaction::json
