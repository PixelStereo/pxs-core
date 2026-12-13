// Inside the interaction runner only: what its files share (a frame's audio, and small helpers on addresses and targets).
#pragma once

#include <pxs/core/interaction/runner.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>

namespace pxs::core::interaction {
namespace runner_detail {

inline double tolerance(const Info &info) { return std::max(info.step, 0.01 * std::abs(info.max - info.min)); }

inline bool startsWith(const std::string &s, const char *prefix)
{
    const std::string_view p(prefix);
    return s.size() >= p.size() && std::string_view(s).substr(0, p.size()) == p;
}

inline bool endsWith(const std::string &s, const char *suffix)
{
    const std::string_view x(suffix);
    return s.size() >= x.size() && std::string_view(s).substr(s.size() - x.size()) == x;
}

inline constexpr char kRgba[] = "rgba";
inline std::string channelPath(const std::string &path, std::size_t c) { return path + '/' + kRgba[c]; }

} // namespace runner_detail
using namespace runner_detail;

// One frame's audio, read once and only when asked. A show commonly maps the same few audio regions to several targets: each exact region
// is measured once per frame, fixed storage avoiding heap work
struct Runner::Audio {
    Host &host;
    struct Band {
        bool input;
        float low, high, value;
    };
    std::array<Band, 32> bands{};
    std::size_t bandCount = 0;
    std::array<std::optional<double>, 2> level{}, onset{};
    std::array<std::optional<OnsetFlux>, 2> flux{};

    double band(bool input, float low, float high)
    {
        for (std::size_t i = 0; i < bandCount; ++i)
            if (bands[i].input == input && bands[i].low == low && bands[i].high == high) return double(bands[i].value);
        const float value = float(host.audioBand(input, double(low), double(high)));
        if (bandCount < bands.size()) bands[bandCount++] = {input, low, high, value};
        return double(value);
    }
    const OnsetFlux &fluxOf(bool input)
    {
        auto &f = flux[input ? 1 : 0];
        if (!f) f = host.audioFlux(input);
        return *f;
    }
    // Band, Level, Onset (a Hit is the detector's: hit())
    double value(const Interaction &it)
    {
        const std::size_t k = it.audioInput ? 1 : 0;
        switch (it.audioFeature) {
        case AudioFeature::Band: return band(it.audioInput, float(it.audioLow), float(it.audioHigh));
        case AudioFeature::Level:
            if (!level[k]) level[k] = host.audioLevel(it.audioInput);
            return *level[k];
        case AudioFeature::Hit:
        case AudioFeature::Onset: break;
        }
        if (!onset[k]) onset[k] = host.audioOnset(it.audioInput);
        return *onset[k];
    }
    double value(const Interaction &it, Processor &proc, double dt)
    {
        return it.audioFeature == AudioFeature::Hit ? proc.hit(fluxOf(it.audioInput), it, dt) : value(it);
    }
};

} // namespace pxs::core::interaction
