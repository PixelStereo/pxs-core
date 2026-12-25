#pragma once
// The physics of a control's numbers (Control::physics; a Points control's balls each have theirs): one body per control, in the 0..1 of
// each number's range, that goes toward where the hand is (Interpolate) or is held to it by a spring and goes on by itself when the hand
// lets go (Mass-Spring). The body and the step are physics.h's; this knows which range and which settings are a control's number's.
#include <pxs/core/controls/control.h>
#include <pxs/core/physics/physics.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pxs::core::controls::motion {

// A control's body: the physics', and when it last moved (the server's clock, in milliseconds)
struct Body : physics::Body {
    bool moving = false;
    std::int64_t movedAt = 0;
};

// Number i of a control: its range (a Points control has an X and a Y for each point, each ball with its own range)
inline void rangeOf(const Control &c, std::size_t i, double *lo, double *hi)
{
    if (c.kind == Control::Kind::Points) {
        const auto r = c.pointRange(i / 2);
        *lo = i % 2 == 0 ? r[0] : r[2];
        *hi = i % 2 == 0 ? r[1] : r[3];
    } else {
        *lo = c.min;
        *hi = c.max;
    }
}

// Its physics: a ball's own, or the control's
inline const Physics &of(const Control &c, std::size_t i)
{
    return c.kind == Control::Kind::Points ? c.physicsOf(i / 2) : c.physics;
}

inline std::vector<double> toUnits(const Control &c, const std::vector<double> &numbers)
{
    std::vector<double> out(numbers.size());
    for (std::size_t i = 0; i < numbers.size(); ++i) {
        double lo = 0, hi = 1;
        rangeOf(c, i, &lo, &hi);
        out[i] = physics::toUnit(numbers[i], lo, hi);
    }
    return out;
}

inline std::vector<double> fromUnits(const Control &c, const std::vector<double> &units)
{
    std::vector<double> out(units.size());
    for (std::size_t i = 0; i < units.size(); ++i) {
        double lo = 0, hi = 1;
        rangeOf(c, i, &lo, &hi);
        out[i] = physics::fromUnit(units[i], lo, hi);
    }
    return out;
}

// One step of dt seconds, each number by its own physics. True while something still moves (or is held by the hand and not there yet)
inline bool step(const Control &c, Body &b, double dt)
{
    std::vector<physics::Settings> each(b.pos.size());
    b.target.resize(b.pos.size(), 0.0);
    for (std::size_t i = 0; i < each.size(); ++i) {
        const Physics &p = of(c, i);
        const physics::Settings &settings = p;
        each[i] = settings;
        if (!p.home || b.holds(i)) continue;
        each[i] = physics::homing(settings);
        double lo = 0, hi = 1;
        rangeOf(c, i, &lo, &hi);
        b.target[i] = physics::toUnit(c.def, lo, hi);
    }
    return physics::step(b, each.data(), each.size(), dt);
}

} // namespace pxs::core::controls::motion
