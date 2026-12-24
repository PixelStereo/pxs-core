#pragma once
// Colours: the swatch of a page, and the picker the host shows when it is pressed.
#include <pxs/ui/controls.h>

#include <string>
#include <vector>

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

// Colours along a line. A press on an empty place adds one, a handle is dragged, dragged away it is taken off (two stay); a
// double click asks the host for its colour, which answers with choose().
class GradientEditor : public Control
{
public:
    struct Stop {
        double at = 0; // 0..1
        Rgb color;
        bool operator==(const Stop &) const = default;
    };
    static constexpr std::size_t kMax = 32;
    static constexpr double kReach = 12, kAway = 44, kInset = 12;

    std::string label;

    const std::vector<Stop> &stops() const { return m_stops; }
    void setStops(std::vector<Stop> stops); // from outside: sorted, 2 to kMax of them, else refused
    int selected() const { return m_selected; }
    Rgb colorAt(double at) const;
    bool choose(Rgb c); // of the selected one
    Rect stripRect() const;
    Point handle(std::size_t i) const;

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool release(Modifiers m = {}) override;
    bool doubleClick(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override; // left and right move, up and down choose another, Activate asks for its colour
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Horizontal; }
    Rect dragRect() const override { return body(label); }
    void restore() override;
    double travelAt(Point p) const;
    int handleUnder(Point p) const;
    void insert(Stop s); // in its place, selected
    std::vector<Stop> m_stops{{0, {0, 0, 0}}, {1, {1, 1, 1}}}, m_before;
    Stop m_hand;         // the one in the hand
    bool m_away = false; // it is off the line
    int m_selected = 0, m_beforeSelected = 0;
};

} // namespace pxs::ui
