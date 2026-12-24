// The variables on their way, the timeline that drives an address, the fades of a preset.
#include "check.h"

#include <pxs/core/scenario/runtime.h>

#include <limits>

using namespace pxs::core;
using namespace pxs::core::scenario;

namespace {

void variables()
{
    VariableInputs inputs;
    Reading reading;
    CHECK(!inputs.fresh(1, 0) && !inputs.advance(1, reading, 0.0, 1));
    CHECK(!inputs.input(1, reading, std::numeric_limits<double>::quiet_NaN(), 0, false, true) && !inputs.fresh(1, 0));
    CHECK(inputs.input(1, reading, 3, 100, false, true) == 3.0 && !inputs.moving(1));
    CHECK(inputs.fresh(1, 100 + VariableInputs::kHeartbeat) && !inputs.fresh(1, 101 + VariableInputs::kHeartbeat));
    CHECK(inputs.input(1, reading, 3, 100, true, true) && inputs.fresh(1, 1000000)); // by hand: nothing to lose
    // With a response time: at once the first time, then on its way
    reading.smoothing = 100;
    CHECK(inputs.input(2, reading, 0, 0, false, false) == 0.0);
    CHECK(!inputs.input(2, reading, 1, 10, false, true) && inputs.moving(2) && inputs.fresh(2, 10));
    const auto next = inputs.advance(2, reading, 0.0, 0.05);
    CHECK(next && *next > 0 && *next < 1 && inputs.moving(2));
    CHECK(inputs.advance(2, reading, next, 60) == 1.0 && !inputs.moving(2));
    CHECK(!inputs.input(2, reading, 5, 20, false, true));
    inputs.stop(2);
    CHECK(!inputs.moving(2) && inputs.fresh(2, 20));
    inputs.forget(2);
    CHECK(!inputs.fresh(2, 20) && inputs.fresh(1, 20));
    inputs.clear();
    CHECK(!inputs.fresh(1, 20));
}

animation::Animation playing(Id id, const std::string &path)
{
    animation::Animation a;
    a.id = id;
    a.state = timeline::State::Playing;
    auto &track = a.tracks.emplace_back();
    track.holder = 5;
    track.path = path;
    track.keys.emplace_back();
    return a;
}

void drivers()
{
    std::map<Id, animation::Animation> timelines{{1, playing(1, "/a")}, {2, playing(2, "/a")}, {3, playing(3, "/b")}};
    Drivers drivers;
    CHECK(drivers.of({5, "/a"}, timelines) == 2 && drivers.of({5, "/b"}, timelines) == 3 && !drivers.of({6, "/a"}, timelines));
    timelines.at(2).state = timeline::State::Paused;
    CHECK(drivers.of({5, "/a"}, timelines) == 2); // not told
    drivers.changed();
    CHECK(drivers.of({5, "/a"}, timelines) == 1);
    timelines.at(1).tracks[0].enabled = false;
    timelines.at(3).tracks[0].keys.clear();
    drivers.changed();
    CHECK(!drivers.of({5, "/a"}, timelines) && !drivers.of({5, "/b"}, timelines));
}

void presets()
{
    CHECK(presetKey({3, "/gain"}) == "/3/gain" && presetKey({kVariableHolder, "7"}) == "/" + std::to_string(kVariableHolder) + "/7");
    CHECK(isCommand({kTimelineHolder, "1/play"}) && !isCommand({kTimelineHolder, "1/seek"}) && !isCommand({kTimelineHolder, "1/speed"}));
    CHECK(!isCommand({3, "/play"}));
    tree::Preset plan, overrides;
    plan.fade = 2;
    plan.delays["/3/gain"] = 0.5;
    const auto plain = presetRamp({{3, "/gain"}, 0.25}, plan, overrides);
    CHECK(plain && plain->target == 0.25 && plain->duration == 2 && plain->delay == 0.5);
    const auto command = presetRamp({{kTimelineHolder, "1/play"}, 1}, plan, overrides);
    CHECK(command && command->duration == 0);
    overrides.values["/3/gain"] = "[0.75]";
    CHECK(presetRamp({{3, "/gain"}, 0.25}, plan, overrides)->target == 0.75);
    overrides.values["/3/gain"] = "[\"loud\"]";
    CHECK(!presetRamp({{3, "/gain"}, 0.25}, plan, overrides));
}

} // namespace

int main()
{
    variables();
    drivers();
    presets();
    return pxs_test::finish("scenario_runtime");
}
