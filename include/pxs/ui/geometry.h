#pragma once
// Logical pixels, y downwards. The host applies its own display scale.
namespace pxs::ui {

struct Point {
    double x = 0, y = 0;
};

struct Rect {
    double x = 0, y = 0, w = 0, h = 0;
    double right() const { return x + w; }
    double bottom() const { return y + h; }
    Point center() const { return {x + w / 2, y + h / 2}; }
    bool contains(Point p) const { return p.x >= x && p.x <= right() && p.y >= y && p.y <= bottom(); }
    Rect inset(double d) const { return {x + d, y + d, w - 2 * d, h - 2 * d}; }
};

} // namespace pxs::ui
