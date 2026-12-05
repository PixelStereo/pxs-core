#pragma once

#include <algorithm>
#include <cmath>

namespace pxs::core::tree {

enum class DisplayScale { Linear, Logarithmic };

// Maps a control's displayed range to position. Values remain in their declared unit.
struct DisplayRange {
    double min = 0., max = 1.;
    DisplayScale scale = DisplayScale::Linear;

    bool logarithmic() const noexcept
    {
        return scale == DisplayScale::Logarithmic && min > 0. && valid();
    }

    double toFraction(double value) const noexcept
    {
        if (!valid() || std::isnan(value) || value <= min) return 0.;
        if (value >= max) return 1.;
        if (logarithmic()) {
            const double start = std::log(min), end = std::log(max);
            if (start < end) return (std::log(value) - start) / (end - start);
        }
        return (value - min) / (max - min);
    }

    double fromFraction(double position) const noexcept
    {
        if (!valid() || std::isnan(position) || position <= 0.) return min;
        if (position >= 1.) return max;
        if (logarithmic()) {
            const double start = std::log(min), end = std::log(max);
            if (start < end) return std::clamp(std::exp(start + position * (end - start)), min, max);
        }
        return (1. - position) * min + position * max;
    }

private:
    bool valid() const noexcept { return std::isfinite(min) && std::isfinite(max) && min < max; }
};

}
