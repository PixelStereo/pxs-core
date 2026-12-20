#pragma once

#include <pxs/core/sequence/document.h>
#include <algorithm>
#include <cstddef>
#include <iterator>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pxs::core::sequence {

enum class AssetKind { Snapshot, Preset, Timeline, Profile, Sequence };

struct Asset {
    AssetKind kind;
    std::uint64_t id;
};

inline bool usesAsset(const Step &step, Asset asset)
{
    if (!asset.id) return false;
    switch (asset.kind) {
    case AssetKind::Snapshot: return step.snapshot == asset.id && !step.timeline && !step.preset;
    case AssetKind::Preset: return step.preset == asset.id;
    case AssetKind::Timeline: return step.timeline == asset.id;
    case AssetKind::Profile: return step.fade.profile == asset.id;
    case AssetKind::Sequence: return step.sequence == asset.id;
    }
    return false;
}

inline std::size_t countAssetUses(std::span<const Step> steps, Asset asset)
{
    std::size_t count = 0;
    for (const auto &step : steps) {
        if (usesAsset(step, asset)) ++count;
        count += countAssetUses(step.actions, asset);
    }
    return count;
}

inline std::size_t countAssetUses(std::span<const Sequence> sequences, Asset asset)
{
    std::size_t count = 0;
    for (const auto &sequence : sequences) count += countAssetUses(sequence.steps, asset);
    return count;
}

inline bool setAsset(Step &step, Asset asset)
{
    if (asset.kind == AssetKind::Profile) {
        if (!step.snapshot && !step.preset) return false;
        step.fade.profile = asset.id;
        return true;
    }
    if (asset.kind == AssetKind::Timeline && !step.timeline) step.action = timeline::Action::Play;
    step.snapshot = asset.kind == AssetKind::Snapshot ? asset.id : 0;
    step.preset = asset.kind == AssetKind::Preset ? asset.id : 0;
    step.timeline = asset.kind == AssetKind::Timeline ? asset.id : 0;
    step.sequence = asset.kind == AssetKind::Sequence ? asset.id : 0;
    return true;
}

inline bool wouldCreateCall(std::span<const Sequence> sequences, std::uint64_t caller, std::uint64_t called)
{
    if (!caller || !called) return false;
    std::set<std::uint64_t> seen;
    const auto visit = [&](const auto &self, std::uint64_t id) -> bool {
        if (id == caller) return true;
        if (!id || !seen.insert(id).second) return false;
        const auto sequence = std::ranges::find(sequences, id, &Sequence::id);
        if (sequence == sequences.end()) return false;
        const auto visitSteps = [&](const auto &walk, const std::vector<Step> &steps) -> bool {
            for (const auto &step : steps)
                if (self(self, step.sequence) || walk(walk, step.actions)) return true;
            return false;
        };
        return visitSteps(visitSteps, sequence->steps);
    };
    return visit(visit, called);
}

// The same tree shape can carry host-owned names without pulling its UI string type into Core.
template<class Name>
struct LibraryNode {
    std::uint64_t snapshot = 0, preset = 0, group = 0;
    Name name;
    bool open = true;
    std::vector<LibraryNode> children;
    bool operator==(const LibraryNode &) const = default;
};

enum class NodeKind { Snapshot, Preset, Group };

struct NodeKey {
    NodeKind kind;
    std::uint64_t id;
    bool operator==(const NodeKey &) const = default;
};

template<class Name>
NodeKey keyOf(const LibraryNode<Name> &node)
{
    if (node.snapshot) return {NodeKind::Snapshot, node.snapshot};
    if (node.preset) return {NodeKind::Preset, node.preset};
    return {NodeKind::Group, node.group};
}

template<class Name>
LibraryNode<Name> *findNode(std::vector<LibraryNode<Name>> &tree, NodeKey key)
{
    for (auto &node : tree) {
        if (keyOf(node) == key) return &node;
        if (auto *found = findNode(node.children, key)) return found;
    }
    return nullptr;
}

template<class Name, class Visitor>
bool visitNode(std::vector<LibraryNode<Name>> &tree, NodeKey key, const Visitor &visit)
{
    for (auto it = tree.begin(); it != tree.end(); ++it) {
        if (keyOf(*it) == key) { visit(tree, it); return true; }
        if (visitNode(it->children, key, visit)) return true;
    }
    return false;
}

template<class Name>
bool takeNode(std::vector<LibraryNode<Name>> &tree, NodeKey key, LibraryNode<Name> &node)
{
    return visitNode(tree, key, [&node](auto &nodes, auto where) {
        node = std::move(*where);
        nodes.erase(where);
    });
}

template<class Name>
bool insertBeside(std::vector<LibraryNode<Name>> &tree, NodeKey target, LibraryNode<Name> node, bool after)
{
    return visitNode(tree, target, [&](auto &nodes, auto where) {
        nodes.insert(where + (after ? 1 : 0), std::move(node));
    });
}

enum class Placement { Before, After, Inside, End };

template<class Name>
bool moveNode(std::vector<LibraryNode<Name>> &tree, NodeKey key, NodeKey target, Placement placement)
{
    if (key == target) return false;
    if (placement != Placement::End && (!target.id || !findNode(tree, target))) return false;
    auto *from = findNode(tree, key);
    if (!from || (target.id && findNode(from->children, target))) return false;
    LibraryNode<Name> node;
    takeNode(tree, key, node);
    auto *onto = target.id ? findNode(tree, target) : nullptr;
    if (!onto || placement == Placement::End) tree.push_back(std::move(node));
    else if (placement == Placement::Inside && target.kind == NodeKind::Group) {
        onto->children.push_back(std::move(node));
        onto->open = true;
    } else {
        insertBeside(tree, target, std::move(node), placement == Placement::After || placement == Placement::Inside);
    }
    return true;
}

template<class Name>
bool ungroupNode(std::vector<LibraryNode<Name>> &tree, std::uint64_t group)
{
    return visitNode(tree, {NodeKind::Group, group}, [](auto &nodes, auto where) {
        auto children = std::move(where->children);
        const auto place = nodes.erase(where);
        nodes.insert(place, std::make_move_iterator(children.begin()), std::make_move_iterator(children.end()));
    });
}

} // namespace pxs::core::sequence
