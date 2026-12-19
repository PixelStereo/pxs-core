#include <pxs/ui/draw.h>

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
    c.paint = paint;
    return c;
}

void DrawList::fillRect(Rect r, double radius, Paint paint)
{
    if (r.w <= 0 || r.h <= 0) return;
    Command &c = add(Command::Kind::FillRect, paint);
    c.rect = r;
    c.radius = radius;
}

void DrawList::strokeRect(Rect r, double radius, double width, Paint paint)
{
    if (r.w <= 0 || r.h <= 0 || width <= 0) return;
    Command &c = add(Command::Kind::StrokeRect, paint);
    c.rect = r;
    c.radius = radius;
    c.width = width;
}

void DrawList::fillCircle(Point center, double radius, Paint paint)
{
    if (radius <= 0) return;
    Command &c = add(Command::Kind::FillCircle, paint);
    c.center = center;
    c.radius = radius;
}

void DrawList::arc(Point center, double radius, double start, double sweep, double width, Paint paint)
{
    if (radius <= 0 || width <= 0 || sweep == 0) return;
    Command &c = add(Command::Kind::Arc, paint);
    c.center = center;
    c.radius = radius;
    c.start = start;
    c.sweep = sweep;
    c.width = width;
}

void DrawList::line(Point from, Point to, double width, Paint paint)
{
    if (width <= 0) return;
    Command &c = add(Command::Kind::Line, paint);
    c.from = from;
    c.to = to;
    c.width = width;
}

void DrawList::text(Rect r, std::string text, double size, Paint paint, Align align, Weight weight)
{
    if (text.empty()) return;
    Command &c = add(Command::Kind::Text, paint);
    c.rect = r;
    c.text = std::move(text);
    c.size = size;
    c.align = align;
    c.weight = weight;
}

void DrawList::value(Rect r, std::string shown, double size, Paint paint, Align align)
{
    if (shown.empty()) return;
    text(r, std::move(shown), size, paint, align);
    m_commands.back().whole = true;
}

} // namespace pxs::ui
