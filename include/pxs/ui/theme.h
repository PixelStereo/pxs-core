#pragma once
// The design tokens shared by every frontend: the palette roles and measures of pxs-qt's graphite theme.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace pxs::ui {

struct Color {
    std::uint8_t r = 0, g = 0, b = 0, a = 255;

    static constexpr Color rgb(std::uint32_t v)
    {
        return {static_cast<std::uint8_t>(v >> 16u), static_cast<std::uint8_t>(v >> 8u), static_cast<std::uint8_t>(v), 255};
    }
    Color alpha(double opacity) const
    {
        Color c = *this;
        c.a = static_cast<std::uint8_t>(std::lround(std::clamp(opacity, 0., 1.) * a));
        return c;
    }
    // Towards another colour: 0 is this one, 1 the other
    Color mix(Color o, double t) const
    {
        t = std::clamp(t, 0., 1.);
        const auto m = [t](std::uint8_t x, std::uint8_t y) { return static_cast<std::uint8_t>(std::lround(x + (y - x) * t)); };
        return {m(r, o.r), m(g, o.g), m(b, o.b), m(a, o.a)};
    }
    bool operator==(const Color &) const = default;
};

struct Theme {
    Color window, base, button, light, midlight, dark, shadow;
    Color accent, secondaryAccent;
    Color text, muted;
    double radius = 8, caption = 11, body = 13;
};

Theme graphite();
Theme porcelain(); // the same roles on light surfaces

} // namespace pxs::ui
