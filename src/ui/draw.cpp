#include <pxs/ui/draw.h>

#include <utility>

namespace pxs::ui {

Paint Paint::linear(Point a, Point b, Color from, Color to)
{
    Paint p(from);
    p.kind = Kind::Linear;
    p.to = to;
    p.a = a;
    p.b = b;
    return p;
}

Paint Paint::radial(Point center, double radius, Color from, Color to)
{
    Paint p(from);
    p.kind = Kind::Radial;
    p.to = to;
    p.a = center;
    p.radius = radius;
    return p;
}

Command &DrawList::add(Command::Kind kind, Paint paint)
{
    Command &c = m_commands.emplace_back();
    c.kind = kind;
    c.paint = std::move(paint);
    return c;
}

void DrawList::fillRect(Rect r, double radius, Paint paint)
{
    if (r.w <= 0 || r.h <= 0) return;
    Command &c = add(Command::Kind::FillRect, std::move(paint));
    c.rect = r;
    c.radius = radius;
}

void DrawList::strokeRect(Rect r, double radius, double width, Paint paint)
{
    if (r.w <= 0 || r.h <= 0 || width <= 0) return;
    Command &c = add(Command::Kind::StrokeRect, std::move(paint));
    c.rect = r;
    c.radius = radius;
    c.width = width;
}

void DrawList::fillCircle(Point center, double radius, Paint paint)
{
    if (radius <= 0) return;
    Command &c = add(Command::Kind::FillCircle, std::move(paint));
    c.center = center;
    c.radius = radius;
}

void DrawList::arc(Point center, double radius, double start, double sweep, double width, Paint paint)
{
    if (radius <= 0 || width <= 0 || sweep == 0) return;
    Command &c = add(Command::Kind::Arc, std::move(paint));
    c.center = center;
    c.radius = radius;
    c.start = start;
    c.sweep = sweep;
    c.width = width;
}

void DrawList::line(Point from, Point to, double width, Paint paint)
{
    if (width <= 0) return;
    Command &c = add(Command::Kind::Line, std::move(paint));
    c.from = from;
    c.to = to;
    c.width = width;
}

void DrawList::text(Rect r, std::string text, double size, Paint paint, Align align, Weight weight)
{
    if (text.empty()) return;
    Command &c = add(Command::Kind::Text, std::move(paint));
    c.rect = r;
    c.text = std::move(text);
    c.size = size;
    c.align = align;
    c.weight = weight;
}

void DrawList::value(Rect r, std::string shown, double size, Paint paint, Align align)
{
    if (shown.empty()) return;
    text(r, std::move(shown), size, std::move(paint), align);
    m_commands.back().whole = true;
}

void DrawList::paragraph(Rect r, std::string words, double size, Paint paint, int lines, Align align)
{
    if (words.empty()) return;
    text(r, std::move(words), size, std::move(paint), align);
    m_commands.back().lines = lines < 1 ? 1 : lines;
}

void DrawList::polyline(std::vector<Point> points, double width, Paint paint)
{
    if (points.size() < 2 || width <= 0) return;
    Command &c = add(Command::Kind::Path, std::move(paint));
    c.points = std::move(points);
    c.width = width;
}

void DrawList::polygon(std::vector<Point> points, Paint paint)
{
    if (points.size() < 3) return;
    add(Command::Kind::Path, std::move(paint)).points = std::move(points);
}

// Always in pairs, even for an empty rect: then nothing shows
void DrawList::pushClip(Rect r, double radius)
{
    Command &c = add(Command::Kind::ClipPush, Paint{});
    c.rect = r;
    c.radius = radius;
}

void DrawList::popClip() { add(Command::Kind::ClipPop, Paint{}); }

} // namespace pxs::ui
