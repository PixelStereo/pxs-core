#pragma once
#include <pxs/core/animation/animation.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace pxs::core::animation {

// Conservative signal bounds including the Bezier control points. A constant signal uses the fallback scale.
inline std::pair<double, double> signalSpan(const Track &track, double live, std::pair<double, double> fallback)
{
    if (track.oscillating && std::abs(track.oscillator.amplitude) > 1e-12)
        return {track.oscillator.center - std::abs(track.oscillator.amplitude), track.oscillator.center + std::abs(track.oscillator.amplitude)};

    double lo = std::numeric_limits<double>::infinity(), hi = -lo;
    const auto include = [&](double value) {
        if (!std::isfinite(value)) return;
        lo = std::min(lo, value);
        hi = std::max(hi, value);
    };
    if (track.oscillating) include(track.oscillator.center);
    else for (std::size_t i = 0; i < track.keys.size(); ++i) {
        include(i == 0 && track.keys.front().isCurrentValue && std::isfinite(live) ? live : track.keys[i].v);
        if (track.mode != Mode::Interpolated || i + 1 >= track.keys.size() || track.keys[i].curve != timeline::kBezier) continue;
        double t1, v1, t2, v2;
        timeline::bezierHandles(track.keys, i, live, &t1, &v1, &t2, &v2);
        include(v1);
        include(v2);
    }
    if (hi - lo > 1e-12) return {lo, hi};
    return {std::min(lo, fallback.first), std::max(hi, fallback.second)};
}

} // namespace pxs::core::animation
