#pragma once

#include <pxs/core/sequence/library.h>
#include <map>
#include <optional>

namespace pxs::core::sequence {

struct ContentKey {
    std::uint64_t owner = 0;
    std::string path;
    auto operator<=>(const ContentKey &) const = default;
};

struct ContentEntry {
    std::string value;
    bool repeatable = false; // a transport, action, or value invalidated by a source change
};

using Content = std::map<ContentKey, ContentEntry>;

inline std::vector<ContentKey> redundantContent(const Content &current, const Content &previous)
{
    std::vector<ContentKey> result;
    for (const auto &[key, entry] : current) {
        const auto old = previous.find(key);
        if (!entry.repeatable && old != previous.end() && !old->second.repeatable && old->second.value == entry.value)
            result.push_back(key);
    }
    return result;
}

template<class Value>
struct ValueDelta {
    const Value *first = nullptr;
    const Value *second = nullptr;
};

// The caller decides which fields constitute the address and which values compare equal.
template<class Value, class Key, class Equal>
std::vector<ValueDelta<Value>> differences(const std::vector<Value> &first, const std::vector<Value> &second,
                                           Key key, Equal equal)
{
    std::map<ContentKey, const Value *> firstByKey, secondByKey;
    for (const auto &value : first) firstByKey.try_emplace(key(value), &value);
    for (const auto &value : second) secondByKey.try_emplace(key(value), &value);
    std::vector<ValueDelta<Value>> result;
    for (const auto &value : first) {
        const auto match = secondByKey.find(key(value));
        if (match == secondByKey.end()) result.push_back({&value, nullptr});
        else if (!equal(value, *match->second)) result.push_back({&value, match->second});
    }
    for (const auto &value : second)
        if (!firstByKey.contains(key(value))) result.push_back({nullptr, &value});
    return result;
}

inline bool staticRecall(const Step &step)
{
    return !step.timeline && !step.sequence && step.actions.empty() && step.fade.isDefault() && step.presetOverrides.values.empty() &&
           step.presetOverrides.actions.empty() && step.presetOverrides.animations.empty() && step.presetOverrides.rewind.empty() &&
           step.presetOverrides.times.empty() && step.presetOverrides.delays.empty() && step.presetOverrides.curves.empty() &&
           !step.control.controlled() && step.control.release == CueRelease{} // else a variable may hold it back, or let it go
           && (step.snapshot || step.preset);
}

inline bool canSimplify(const Sequence &sequence, std::size_t index)
{
    return index > 0 && index < sequence.steps.size() && staticRecall(sequence.steps[index])
        && staticRecall(sequence.steps[index - 1]);
}

// Reconstruct the stored predecessor. Hosts supply their content adapter and structural invalidation policy.
template<class Preset, class Read, class Merge>
std::optional<Preset> predecessor(const Sequence &sequence, std::size_t index, Read read, Merge merge)
{
    if (!canSimplify(sequence, index)) return std::nullopt;
    std::optional<Preset> state;
    for (std::size_t i = 0; i < index; ++i) {
        const auto &step = sequence.steps[i];
        if (!staticRecall(step)) { state.reset(); continue; }
        auto next = read(step);
        if (!next) { state.reset(); continue; }
        if (!state) state = std::move(next);
        else merge(*state, *next);
    }
    return state;
}

} // namespace pxs::core::sequence
