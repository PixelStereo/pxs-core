#pragma once

#include <pxs/core/sequence/document.h>
#include <algorithm>
#include <span>

namespace pxs::core::sequence {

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
        if (step.actions.empty()) group.actions.push_back(step);
        else group.actions.insert(group.actions.end(), step.actions.begin(), step.actions.end());
        if (group.actions.size() > 64) return false;
    }
    for (auto &action : group.actions) {
        action.runtimeId = 0;
        action.next = Continue::Wait;
        action.at = -1;
        action.folder = 0;
    }
    group.actions.front().preWait = 0;
    group.actions.front().description.clear();
    group.actions.back().postWait = 0;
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
