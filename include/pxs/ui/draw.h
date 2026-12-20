#pragma once
// The rendering boundary: a widget describes itself as a list of commands, and the host replays them with its own 2D API
// (cairo, QPainter, a Flutter CustomPainter). Commands are painted in order. A text never leaves its rect: the host elides what
// does not fit, except a value (`whole`), which it draws smaller: a cut number reads as another one.
#include <pxs/ui/geometry.h>
#include <pxs/ui/theme.h>

#include <string>
#include <utility>
#include <vector>

namespace pxs::ui {

struct Paint {
    enum class Kind { Solid, Linear, Radial };
    Kind kind = Kind::Solid;
    Color from, to;
    std::vector<std::pair<double, Color>> stops; // Linear: more colours between the two, each at 0..1 of the axis
    Point a, b;        // Linear: the axis from `from` to `to`. Radial: `a` is the centre
    double radius = 0; // Radial: where `to` is reached

    Paint() = default;
    Paint(Color c) : from(c), to(c) {} // a plain colour is a paint
    static Paint linear(Point a, Point b, Color from, Color to);
    static Paint radial(Point center, double radius, Color from, Color to);
};

enum class Align { Left, Center, Right };
enum class Weight { Regular, Bold };

struct Command {
    enum class Kind {
        FillRect,   // rect, radius (rounded corners), paint
        StrokeRect, // rect, radius, width, paint
        FillCircle, // center, radius, paint
        Arc,        // center, radius, start, sweep (radians, clockwise from the x axis), width, paint; round ends
        Line,       // from, to, width, paint; round ends
        Text,       // rect (the text is centred vertically in it), text, size, weight, align, paint
        Path,       // points; width 0: the filled polygon, else the line through them (round joins and ends)
        ClipPush,   // rect, radius: what follows stays inside, until the matching ClipPop
        ClipPop,
    };
    Kind kind = Kind::FillRect;
    Rect rect;
    Point center, from, to;
    double radius = 0, width = 0, start = 0, sweep = 0, size = 0;
    Weight weight = Weight::Regular;
    Align align = Align::Center;
    bool whole = false; // Text: never cut
    int lines = 1;      // Text: wrapped over at most that many
    Paint paint;
    std::string text;
    std::vector<Point> points;
};

class DrawList
{
public:
    void fillRect(Rect r, double radius, Paint paint);
    void strokeRect(Rect r, double radius, double width, Paint paint);
    void fillCircle(Point center, double radius, Paint paint);
    void arc(Point center, double radius, double start, double sweep, double width, Paint paint);
    void line(Point from, Point to, double width, Paint paint);
    void text(Rect r, std::string text, double size, Paint paint, Align align = Align::Center, Weight weight = Weight::Regular);
    void value(Rect r, std::string text, double size, Paint paint, Align align = Align::Center); // a text that is never cut

    void paragraph(Rect r, std::string text, double size, Paint paint, int lines, Align align = Align::Left);
    void polyline(std::vector<Point> points, double width, Paint paint);
    void polygon(std::vector<Point> points, Paint paint);
    void pushClip(Rect r, double radius);
    void popClip();

    const std::vector<Command> &commands() const { return m_commands; }
    void clear() { m_commands.clear(); }

private:
    Command &add(Command::Kind kind, Paint paint);
    std::vector<Command> m_commands;
};

} // namespace pxs::ui
