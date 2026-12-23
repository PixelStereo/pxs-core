#pragma once
// What the arrows of the keyboard do to a number, the same for every control that holds one.
#include <pxs/ui/controls.h>

#include <algorithm>
#include <cmath>

namespace pxs::ui {

// 1: more, -1: less, 0: not an arrow
inline int direction(Key k)
{
    if (k == Key::Up || k == Key::Right) return 1;
    return k == Key::Down || k == Key::Left ? -1 : 0;
}

// By that much of the travel, and at least by one step: a step wider than it is not rounded back to where the number was
inline void nudgeTravel(Number &n, int direction, double travel)
{
    const double before = n.value();
    if (n.edit(n.fromTravel(n.toTravel(before) + direction * travel))) return;
    n.edit(before + direction * (n.step > 0 ? n.step : n.whole ? 1. : std::pow(10., -std::clamp(n.decimals, 0, 12))));
}

// By 2 % of the travel (Shift: ten times more, Alt+Shift: ten times less); a whole number without a step goes one by one
inline void nudge(Number &n, int direction, double speed)
{
    if (n.whole && n.step <= 0)
        n.edit(n.value() + direction);
    else
        nudgeTravel(n, direction, 0.02 * speed);
}

} // namespace pxs::ui
