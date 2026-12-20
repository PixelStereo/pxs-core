#pragma once
// Colours: the swatch of a page, and the picker the host shows when it is pressed.
#include <pxs/ui/controls.h>

#include <string>

namespace pxs::ui {

// Red, green and blue, each 0..1
struct Rgb {
    double r = 1, g = 1, b = 1;
    bool operator==(const Rgb &) const = default;
};

// Hue 0..1 of a turn, saturation, value
struct Hsv {
    double h = 0, s = 0, v = 1;
};

Rgb toRgb(Hsv c);
Hsv toHsv(Rgb c);
Color toColor(Rgb c);
std::string toHex(Rgb c); // "#RRGGBB"

class ColorSwatch : public Opener
{
public:
    std::string label;
    Rgb value;

    bool choose(Rgb c); // what the sheet came back with
    bool key(Key k, Modifiers m = {}) override;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Hand; }
    Rect dragRect() const override { return body(label); }
    bool hit(Point p) const override { return body(label).contains(p); }
    void open() override
    {
        if (onRequest) onRequest(Request::ColorSheet);
    }
};

// A saturation and value square over a hue bar. It keeps the hue of a grey, so that the hand does not lose its place.
class ColorPicker : public Control
{
public:
    std::string label;

    Rgb value() const { return toRgb(m_hsv); }
    Hsv hsv() const { return m_hsv; }
    void setValue(Rgb c); // from outside: never signals

    Rect squareRect() const;
    Rect hueRect() const;

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    bool wheel(Point p, double steps, Modifiers m = {}) override; // over the hue bar
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Cross; }
    Rect dragRect() const override { return body(label); }
    void restore() override { m_hsv = m_before; }
    void apply(Point p);
    Hsv m_hsv, m_before;
    bool m_onHue = false;
};

} // namespace pxs::ui
