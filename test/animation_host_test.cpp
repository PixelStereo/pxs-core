#include <pxs/core/animation/host.h>

#include "check.h"

using namespace pxs::core::animation;
using pxs::core::tree::ParamInfo;

namespace {

// Four things a track can drive: a number 0..10, a switch, a choice and an action
class Fixture : public Host {
public:
    std::vector<ParamInfo> animatableParams(std::uint64_t holder) const override
    {
        if (holder != 7) return {};
        ParamInfo level;
        level.path = "level";
        level.min = 0;
        level.max = 10;
        ParamInfo on;
        on.path = "on";
        on.type = ParamInfo::Type::Bool;
        ParamInfo mode;
        mode.path = "mode";
        mode.type = ParamInfo::Type::Choice;
        ParamInfo go;
        go.path = "go";
        go.type = ParamInfo::Type::Trigger;
        return {level, on, mode, go};
    }
    bool animParamValue(std::uint64_t, const std::string &path, double *value) const override
    {
        if (path != "level") return false;
        *value = 2.5;
        return true;
    }
};

void defaults()
{
    const Fixture host;
    double center = -1, amplitude = -1;
    host.waveAround(7, "level", &center, &amplitude);
    CHECK_EQ(center, 5.0); // the middle of its range, half of it
    CHECK_EQ(amplitude, 5.0);
    host.waveAround(7, "unknown", &center, &amplitude); // not declared: 0..1
    CHECK_EQ(center, 0.5);
    CHECK_EQ(amplitude, 0.5);

    ParamInfo info;
    CHECK(host.parameterInfo(7, "mode", &info) && info.type == ParamInfo::Type::Choice);
    CHECK(!host.parameterInfo(7, "nothing", &info));
    CHECK(!host.parameterInfo(8, "level", &info)); // another holder
}

void modes()
{
    const Fixture host;
    CHECK(host.trackModes(7, "level").interpolate && host.trackModes(7, "level").hold); // a number: both
    CHECK(!host.trackModes(7, "on").interpolate && host.trackModes(7, "on").hold);      // a switch: held
    CHECK(!host.trackModes(7, "mode").interpolate && host.trackModes(7, "mode").hold);  // a choice: held
    CHECK(!host.trackModes(7, "go").interpolate && !host.trackModes(7, "go").hold);     // an action: flags only
    CHECK(host.trackModes(7, "").interpolate && host.trackModes(7, "").hold);           // no target yet: both
    CHECK(host.trackModes(7, "unknown").interpolate);                                   // undeclared: both
}

void optionalParts()
{
    const Fixture host;
    CHECK(!host.externalAnimationRange(7, "level"));
    CHECK(host.animatableColors(7).empty() && host.animatablePoints(7).empty());
    std::array<double, 3> rgb{};
    CHECK(!host.animColorValue(7, "color", &rgb));
    double input = 0;
    std::vector<double> after;
    CHECK(!host.animationFilterSignal(Player::filterKey(7, 0, 0), &input, &after));
    double value = 0;
    CHECK(host.animParamValue(7, "level", &value) && value == 2.5);
}

} // namespace

int main()
{
    defaults();
    modes();
    optionalParts();
    return pxs_test::finish("animation_host");
}
