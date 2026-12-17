#include <pxs/core/sequence/simplify.h>

#include <iostream>

int main()
{
    using namespace pxs::core::sequence;
    const auto require = [](bool ok, const char *why) {
        if (!ok) std::cerr << why << '\n';
        return ok;
    };
    bool ok = true;
    using Node = LibraryNode<std::string>;
    std::vector<Node> library{{.group = 1, .name = "outer", .children = {{.group = 2, .name = "inner"}}},
                              {.snapshot = 3, .name = "scene"}};
    ok &= require(!moveNode(library, {NodeKind::Group, 1}, {NodeKind::Group, 2}, Placement::Inside),
                  "A group must not move inside its descendant");
    ok &= require(moveNode(library, {NodeKind::Snapshot, 3}, {NodeKind::Group, 2}, Placement::Inside),
                  "A snapshot can move into a nested group");
    ok &= require(ungroupNode(library, 2) && library.front().children.front().snapshot == 3,
                  "Ungroup preserves the member");
    const Step recall{.preset = 42};
    const Sequence a{.id = 1, .steps = {recall, {.sequence = 2}}};
    const Sequence b{.id = 2, .steps = {{.actions = {recall, {.sequence = 3}}}}};
    const std::vector<Sequence> sequences{a, b};
    ok &= require(countAssetUses(sequences, {AssetKind::Preset, 42}) == 2, "Count a grouped preset");
    ok &= require(wouldCreateCall(sequences, 3, 1), "Detect a nested sequence cycle");
    const Sequence sequence{.steps = {recall, {.timeline = 4}, {.preset = 43}, {.preset = 44}}};
    const auto prior = predecessor<int>(sequence, 3, [](const Step &step) {
        return std::optional(int(step.preset));
    }, [](int &sum, int next) { sum += next; });
    ok &= require(prior == 43, "Stop folding through a timeline");
    const Content previous{{{1, "level"}, {"0.5"}}, {{1, "trigger"}, {"true"}}};
    const Content current{{{1, "level"}, {"0.5"}}, {{1, "trigger"}, {"true", true}}};
    const auto redundant = redundantContent(current, previous);
    ok &= require(redundant.size() == 1 && redundant.front().path == "level", "Keep a repeatable command");
    return ok ? 0 : 1;
}
