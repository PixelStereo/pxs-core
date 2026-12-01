// The interactions' JSON is the one pxs-qt writes (NyxMap's projects): a document written by pxs-qt's Interaction::toJson,
// InteractionGroup::toJson and InteractionGraph::toJson (interaction_document_qt.json) is read, and written back the same
#include <pxs/core/interaction/runner.h>

#include <nlohmann/json.hpp>

#include "check.h"

#include <fstream>
#include <sstream>

using namespace pxs::core;
using namespace pxs::core::interaction;
using Json = nlohmann::json;

namespace {
class NoHost : public Host
{
public:
    bool info(std::uint64_t, const std::string &, Info *) const override { return false; }
    bool read(std::uint64_t, const std::string &, double *) const override { return false; }
    bool write(std::uint64_t, const std::string &, const Value &) override { return false; }
};
} // namespace

int main()
{
    std::ifstream file(PXS_INTERACTION_DOCUMENT);
    std::stringstream text;
    text << file.rdbuf();
    CHECK(!text.str().empty());
    NoHost host;
    Runner runner(host);
    std::string error;
    CHECK(runner.load(text.str(), &error));
    CHECK_EQ(error, std::string());
    CHECK_EQ(runner.interactions().size(), std::size_t(6));
    CHECK_EQ(runner.graph().nodes.size(), std::size_t(6));
    // Written back: the same JSON, key for key (numbers compared as numbers: 1 and 1.0 are one). Each interaction through the format alone
    // (the runner names those that have none, as NyxMap does when it opens a project), the groups and the graph through the runner
    const Json qt = Json::parse(text.str());
    for (const Json &item : qt.at("interactions")) {
        const auto it = interactionFromJson(item.dump());
        CHECK(it.has_value());
        if (!it) continue;
        const Json back = Json::parse(toJson(*it));
        CHECK(back == item);
        if (back != item) std::fprintf(stderr, "qt:   %s\ncore: %s\n", item.dump().c_str(), back.dump().c_str());
    }
    const Json core = Json::parse(runner.toJson());
    CHECK(core.at("interaction_groups") == qt.at("interaction_groups"));
    CHECK(core.at("interaction_graph") == qt.at("interaction_graph"));
    CHECK(Json::parse(toJson(*graphFromJson(qt.at("interaction_graph").dump()))) == qt.at("interaction_graph"));
    if (runner.interactions().size() == 6) {
        const Interaction &osc = runner.interactions()[2];
        CHECK(osc.xyInputs.size() == 1 && osc.xyInputs[0].oscArgument == 1);
        const Interaction &action = runner.interactions()[5];
        CHECK(action.isAction() && action.onTrue.size() == 2 && action.onTrue[1].sendsOsc());
    }
    return pxs_test::finish("interaction_compat");
}
