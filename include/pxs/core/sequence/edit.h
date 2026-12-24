#pragma once

#include <pxs/core/sequence/document.h>
#include <algorithm>
#include <span>
#include <set>
#include <utility>

namespace pxs::core::sequence {

inline std::pair<int, int> folderRange(const Sequence &sequence, int step)
{
    if (step < 0 || step >= int(sequence.steps.size())) return {-1, -1};
    const auto folder = sequence.steps[std::size_t(step)].folder;
    int first = step, last = step;
    if (folder) {
        while (first > 0 && sequence.steps[std::size_t(first - 1)].folder == folder) --first;
        while (last + 1 < int(sequence.steps.size()) && sequence.steps[std::size_t(last + 1)].folder == folder) ++last;
    }
    return {first, last};
}

inline std::uint64_t newFolderId(const Sequence &sequence)
{
    std::uint64_t id = 0;
    for (const auto &step : sequence.steps) id = std::max(id, step.folder);
    for (const auto closed : sequence.closedFolders) id = std::max(id, closed);
    return id + 1;
}

// A move can split a folder into separate visual groups.
inline void normalizeFolders(Sequence &sequence)
{
    std::set<std::uint64_t> seen;
    std::uint64_t previous = 0, renamed = 0, next = newFolderId(sequence);
    for (auto &step : sequence.steps) {
        const auto old = step.folder;
        if (old && old == previous) step.folder = renamed;
        else if (old && seen.contains(old)) step.folder = renamed = next++;
        else renamed = old;
        previous = old;
        if (old) seen.insert(old);
    }
    std::erase_if(sequence.closedFolders, [&](auto id) { return !seen.contains(id); });
}

inline bool groupTogether(Sequence &sequence, int first, int last, bool leaveFolder = false)
{
    if (first < 0 || last < first || last >= int(sequence.steps.size())) return false;
    auto group = sequence.steps[std::size_t(first)];
    group.open = true;
    if (leaveFolder) group.folder = 0;
    group.snapshot = group.timeline = group.preset = group.sequence = 0;
    group.actions.clear();
    for (int row = first; row <= last; ++row) {
        const auto &step = sequence.steps[std::size_t(row)];
        if (row != first && step.at >= 0) return false;
        if (step.actions.empty()) group.actions.push_back(step);
        else {
            const auto start = group.actions.size();
            group.actions.insert(group.actions.end(), step.actions.begin(), step.actions.end());
            auto &front = group.actions[start];
            if (row != first) front.preWait += step.preWait;
            if (row != last) group.actions.back().postWait += step.postWait;
            if (row != first && !step.description.empty()) front.description = step.description;
        }
        if (group.actions.size() > 64) return false;
    }
    for (auto &action : group.actions) {
        action.runtimeId = 0;
        action.next = Continue::Wait;
        action.at = -1;
        action.folder = 0;
    }
    // The ends' own waits and name are the group's now; a group taken in keeps those of its actions
    if (sequence.steps[std::size_t(first)].actions.empty()) {
        group.actions.front().preWait = 0;
        group.actions.front().description.clear();
    }
    if (sequence.steps[std::size_t(last)].actions.empty()) group.actions.back().postWait = 0;
    group.postWait = sequence.steps[std::size_t(last)].postWait;
    group.next = sequence.steps[std::size_t(last)].next;
    sequence.steps.erase(sequence.steps.begin() + first, sequence.steps.begin() + last + 1);
    sequence.steps.insert(sequence.steps.begin() + first, std::move(group));
    return true;
}

inline bool splitGroup(Sequence &sequence, int row, std::uint64_t folder = 0)
{
    if (row < 0 || row >= int(sequence.steps.size())) return false;
    const auto &group = sequence.steps[std::size_t(row)];
    if (group.actions.empty()) return false;
    auto actions = group.actions;
    for (auto &action : actions) {
        action.runtimeId = 0;
        action.next = folder ? Continue::Wait : Continue::AutoFollow;
        action.folder = folder ? folder : group.folder;
    }
    // The score names the group and holds it, not what is inside: its section and its part go to the steps that were in the same ones as
    // the first, the rest to the first
    const auto was = actions.front();
    for (auto &action : actions) {
        if (action.section != was.section) continue;
        action.section = group.section;
        action.control.holds[0] = group.control.holds[0];
        if (action.group != was.group) continue;
        action.group = group.group;
        action.control.holds[1] = group.control.holds[1];
    }
    actions.front().scene = group.scene;
    actions.front().control = group.control;
    actions.front().runtimeId = group.runtimeId;
    actions.front().preWait += group.preWait;
    actions.front().at = group.at;
    if (folder) actions.front().quantize = group.quantize;
    if (!group.description.empty()) actions.front().description = group.description;
    actions.back().postWait += group.postWait;
    actions.back().next = group.next;
    sequence.steps.erase(sequence.steps.begin() + row);
    sequence.steps.insert(sequence.steps.begin() + row, actions.begin(), actions.end());
    return true;
}

inline std::vector<Step> duplicateSteps(std::span<const Step> steps)
{
    std::vector<Step> copies(steps.begin(), steps.end());
    for (auto &step : copies) {
        step.runtimeId = 0;
        step.at = -1;
    }
    return copies;
}

} // namespace pxs::core::sequence
