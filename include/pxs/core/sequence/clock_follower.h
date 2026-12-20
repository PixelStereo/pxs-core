#pragma once

#include <pxs/core/sequence/document.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

namespace pxs::core::sequence {

// A clock source is a host parameter in seconds. Small forward steps fire all crossed cues;
// seeks or loops chase the last cue at the destination. The host chooses how to read the clock.
class ClockFollower {
public:
    // Seed is silent on attachment. Chase emits the last cue at or before the first sample.
    enum class Initial { Seed, Chase };
    enum class Motion { Detect, Continuous, Seek };
    void setSequences(std::span<const Sequence> sequences)
    {
        std::vector<Clock> clocks;
        for (const auto &sequence : sequences) {
            if (sequence.clockParam.empty()) continue;
            Clock clock{sequence.id, sequence.clockLayer, sequence.clockParam, sequence.editMode, {}};
            for (const auto &cue : sequence.steps)
                if (cue.at >= 0) clock.cues.emplace_back(cue.at, cue.runtimeId);
            if (clock.cues.empty()) continue;
            std::stable_sort(clock.cues.begin(), clock.cues.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
            for (const auto &old : m_clocks)
                if (old.id == clock.id && old.layer == clock.layer && old.path == clock.path && old.muted == clock.muted)
                    clock.last = old.last;
            clocks.push_back(std::move(clock));
        }
        m_clocks = std::move(clocks);
    }

    template<class Read, class Fire>
    void advance(Read read, Fire fire, bool held = false, Initial initial = Initial::Seed,
                 Motion motion = Motion::Detect)
    {
        std::vector<std::pair<std::uint64_t, std::uint64_t>> crossed;
        for (auto &clock : m_clocks) {
            const double now = read(clock.layer, clock.path);
            if (!std::isfinite(now)) continue;
            const double last = clock.last;
            clock.last = now;
            const bool first = !std::isfinite(last);
            if (held || clock.muted || (first && initial == Initial::Seed) || now == last) continue;
            const auto upper = [&](double value) {
                return std::upper_bound(clock.cues.begin(), clock.cues.end(), value,
                                        [](double t, const auto &cue) { return t < cue.first; });
            };
            const auto end = upper(now);
            if (!first && now > last && (motion == Motion::Continuous
                || (motion == Motion::Detect && now - last <= 1.0))) {
                for (auto cue = upper(last); cue != end; ++cue) crossed.emplace_back(clock.id, cue->second);
            } else if (end != clock.cues.begin()) {
                crossed.emplace_back(clock.id, std::prev(end)->second);
            }
        }
        for (const auto &[sequence, cue] : crossed) fire(sequence, cue);
    }

    void reset() { m_clocks.clear(); }

private:
    struct Clock {
        std::uint64_t id, layer;
        std::string path;
        bool muted;
        std::vector<std::pair<double, std::uint64_t>> cues;
        double last = std::numeric_limits<double>::quiet_NaN();
    };
    std::vector<Clock> m_clocks;
};

} // namespace pxs::core::sequence
