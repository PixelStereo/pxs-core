#pragma once
// What a timeline editor asks of the application that holds the timelines: the numbers a track can drive on a holder (a layer, a
// device: its id) and where each is now. An application gives one object that answers; the editor never reaches the rest of the
// application. A holder of id 0 is the application's own (the composition, the device). Paths are UTF-8, as the tree writes them.
#include <pxs/core/animation/animation.h>
#include <pxs/core/tree/parameter.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pxs::core::animation {

// The ways a target can be driven by keys: interpolated, held in steps. Neither: flags only
struct TrackModes {
    bool interpolate = true, hold = true;
};

class Host {
public:
    virtual ~Host() = default;
    // The numbers of a holder a track can drive, with their ranges (ParamInfo::label "Category › Name" puts them in sub-menus)
    virtual std::vector<tree::ParamInfo> animatableParams(std::uint64_t holder) const = 0;
    virtual std::optional<std::pair<double, double>> externalAnimationRange(std::uint64_t, const std::string &) const { return {}; }
    // Its value now; false: it has none at that address
    virtual bool animParamValue(std::uint64_t holder, const std::string &path, double *value) const = 0;
    // The colours (driven as path/r, path/g, path/b together) and the points (path/x, path/y), path without the component
    virtual std::vector<tree::ParamInfo> animatableColors(std::uint64_t) const { return {}; }
    virtual std::vector<tree::ParamInfo> animatablePoints(std::uint64_t) const { return {}; }
    virtual bool animColorValue(std::uint64_t, const std::string &, std::array<double, 3> *) const { return false; }
    // Where a wave goes around this number: its center and amplitude (by default, the middle of its range and half of it)
    virtual void waveAround(std::uint64_t holder, const std::string &path, double *center, double *amplitude) const;
    // By default, from its declaration: an action takes flags only, a switch or a choice is not interpolated
    virtual TrackModes trackModes(std::uint64_t holder, const std::string &path) const;
    // The declaration of what is at that address (the target of flags: an action, a switch, a choice, a number)
    virtual bool parameterInfo(std::uint64_t holder, const std::string &path, tree::ParamInfo *info) const;
    // A track's filtered value, as last computed: what came in, then the value after each filter. The holder, the timeline (a holder's
    // own animation: 0) and the track (Player::Key: its index, and a point's axis). false: none
    virtual bool animationFilterSignal(const Player::Key &, double *, std::vector<double> *) const { return false; }
};

} // namespace pxs::core::animation
