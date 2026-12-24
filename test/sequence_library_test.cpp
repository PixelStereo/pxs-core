#include <pxs/core/sequence/clock_follower.h>
#include <pxs/core/sequence/edit.h>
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
    Sequence timed{};
    timed.clockParam = "/clock";
    timed.steps.resize(3);
    for (std::size_t i = 0; i < timed.steps.size(); ++i) {
        timed.steps[i].at = double(i);
        timed.steps[i].runtimeId = i + 1;
    }
    ClockFollower follower;
    follower.setSequences(std::span(&timed, 1));
    std::vector<std::uint64_t> fired;
    const auto fire = [&](auto, auto id) { fired.push_back(id); };
    follower.advance([](auto, const auto &) { return 0.; }, fire, false, ClockFollower::Initial::Chase);
    follower.advance([](auto, const auto &) { return 2.; }, fire, false, ClockFollower::Initial::Seed,
                     ClockFollower::Motion::Continuous);
    ok &= require(fired == std::vector<std::uint64_t>{1, 2, 3}, "Chase zero and catch up a delayed clock");
    Sequence nested{};
    nested.steps.resize(3);
    nested.steps[1].postWait = 4;
    ok &= require(groupTogether(nested, 0, 1) && groupTogether(nested, 0, 1)
                  && splitGroup(nested, 0) && nested.steps[1].postWait == 4,
                  "Regrouping preserves the inner group post-wait");
    // A group taken into another one keeps the waits and the name of its own actions; its own are the new group's
    Sequence waits{};
    waits.steps.resize(2);
    waits.steps[0].preWait = 1;
    waits.steps[0].description = "scene";
    waits.steps[0].actions.resize(2);
    waits.steps[0].actions[0].preWait = 2;
    waits.steps[0].actions[0].description = "light";
    waits.steps[1].postWait = 3;
    waits.steps[1].actions.resize(2);
    waits.steps[1].actions[1].postWait = 4;
    ok &= require(groupTogether(waits, 0, 1) && waits.steps.size() == 1 && waits.steps[0].actions.size() == 4,
                  "Two groups make one");
    const Step &whole = waits.steps[0];
    ok &= require(whole.preWait == 1 && whole.actions[0].preWait == 2 && whole.postWait == 3 && whole.actions[3].postWait == 4,
                  "Grouping keeps the waits inside the groups at both ends");
    ok &= require(whole.description == "scene" && whole.actions[0].description == "light", "Grouping keeps the names inside");
    // What the score says of a group, once it is split: its scene and its own hold go to its first step, its section to all that were in it
    Sequence score{};
    score.steps.resize(4);
    for (Step &step : score.steps) step.section = "verse";
    score.steps[2].section = "chorus";
    score.steps[0].scene = "one";
    score.steps[1].control.holds[2] = 9;
    ok &= require(groupTogether(score, 0, 2) && score.steps.size() == 2, "Three steps make a group");
    Step &named = score.steps[0];
    named.scene = "two";
    named.section = "bridge";
    named.control.holds = {5, 0, 7};
    named.control.release.seconds = 3;
    ok &= require(splitGroup(score, 0) && score.steps.size() == 4, "And three steps again");
    const std::vector<Step> &split = score.steps;
    ok &= require(split[0].scene == "two" && split[0].control.holds[2] == 7 && split[0].control.release.seconds == 3,
                  "Splitting keeps the scene, the hold and the release of the group");
    ok &= require(split[0].section == "bridge" && split[1].section == "bridge" && split[1].scene.empty(), "Splitting keeps the section");
    ok &= require(split[0].control.holds[0] == 5 && split[1].control.holds[0] == 5 && split[1].control.holds[2] == 9,
                  "Splitting keeps the hold of the section, and each step's own");
    ok &= require(split[2].section == "chorus" && split[2].control.holds[0] == 0, "A step of another section stays in it");
    nested.steps[1].at = 12;
    ok &= require(!groupTogether(nested, 0, 1) && nested.steps.size() == 3,
                  "Grouping must not discard a timed cue");
    using Node = LibraryNode<std::string>;
    std::vector<Node> library{{.group = 1, .name = "outer", .children = {{.group = 2, .name = "inner", .children = {}}}},
                              {.snapshot = 3, .name = "scene", .children = {}}};
    ok &= require(!moveNode(library, {NodeKind::Group, 1}, {NodeKind::Group, 99}, Placement::Inside)
                  && library.front().group == 1, "Stale destination must leave the tree untouched");
    ok &= require(!moveNode(library, {NodeKind::Group, 1}, {NodeKind::Group, 2}, Placement::Inside),
                  "A group must not move inside its descendant");
    ok &= require(moveNode(library, {NodeKind::Snapshot, 3}, {NodeKind::Group, 2}, Placement::Inside),
                  "A snapshot can move into a nested group");
    ok &= require(ungroupNode(library, 2) && library.front().children.front().snapshot == 3,
                  "Ungroup preserves the member");
    const Step recall{.description = {}, .fade = {}, .preset = 42, .presetOverrides = {}, .actions = {}};
    auto faded = recall;
    faded.fade.seconds = 2;
    ok &= require(!staticRecall(faded), "A timed recall cannot be folded into a static delta");
    auto held = recall;
    held.control.holds[2] = 5;
    auto released = recall;
    released.control.release.mode = CueRelease::Mode::Fade;
    ok &= require(!staticRecall(held) && !staticRecall(released), "What a variable may hold back or let go is no base for a delta");
    const Sequence a{.id = 1, .name = {}, .closedFolders = {}, .steps = {recall, {.description = {}, .fade = {}, .presetOverrides = {}, .sequence = 2, .actions = {}}}, .clockParam = {}};
    const Sequence b{.id = 2, .name = {}, .closedFolders = {}, .steps = {{.description = {}, .fade = {}, .presetOverrides = {}, .actions = {recall, {.description = {}, .fade = {}, .presetOverrides = {}, .sequence = 3, .actions = {}}}}}, .clockParam = {}};
    const std::vector<Sequence> sequences{a, b};
    ok &= require(countAssetUses(sequences, {AssetKind::Preset, 42}) == 2, "Count a grouped preset");
    ok &= require(wouldCreateCall(sequences, 3, 1), "Detect a nested sequence cycle");
    const Sequence sequence{.name = {}, .closedFolders = {}, .steps = {recall, {.description = {}, .timeline = 4, .fade = {}, .presetOverrides = {}, .actions = {}}, {.description = {}, .fade = {}, .preset = 43, .presetOverrides = {}, .actions = {}}, {.description = {}, .fade = {}, .preset = 44, .presetOverrides = {}, .actions = {}}}, .clockParam = {}};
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
