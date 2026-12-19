#include "cairo_painter.h"

#include <algorithm>
#include <cmath>
#include <string>

using namespace pxs::ui;

namespace {

constexpr double kPi = 3.14159265358979323846;

void addStop(cairo_pattern_t *p, double at, Color c)
{
    cairo_pattern_add_color_stop_rgba(p, at, c.r / 255., c.g / 255., c.b / 255., c.a / 255.);
}

void setPaint(cairo_t *cr, const Paint &paint)
{
    if (paint.kind == Paint::Kind::Solid) {
        const Color c = paint.from;
        cairo_set_source_rgba(cr, c.r / 255., c.g / 255., c.b / 255., c.a / 255.);
        return;
    }
    cairo_pattern_t *p = paint.kind == Paint::Kind::Linear
                             ? cairo_pattern_create_linear(paint.a.x, paint.a.y, paint.b.x, paint.b.y)
                             : cairo_pattern_create_radial(paint.a.x, paint.a.y, 0, paint.a.x, paint.a.y, paint.radius);
    addStop(p, 0, paint.from);
    addStop(p, 1, paint.to);
    cairo_set_source(cr, p);
    cairo_pattern_destroy(p);
}

void roundRect(cairo_t *cr, const Rect &r, double radius)
{
    const double k = std::max(0., std::min({radius, r.w / 2, r.h / 2}));
    cairo_new_sub_path(cr);
    cairo_arc(cr, r.right() - k, r.y + k, k, -kPi / 2, 0);
    cairo_arc(cr, r.right() - k, r.bottom() - k, k, 0, kPi / 2);
    cairo_arc(cr, r.x + k, r.bottom() - k, k, kPi / 2, kPi);
    cairo_arc(cr, r.x + k, r.y + k, k, kPi, 1.5 * kPi);
    cairo_close_path(cr);
}

void text(cairo_t *cr, const Command &c)
{
    cairo_select_font_face(cr, "Helvetica Neue", CAIRO_FONT_SLANT_NORMAL,
                           c.weight == Weight::Bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, c.size);
    cairo_text_extents_t extents;
    cairo_text_extents(cr, c.text.c_str(), &extents);
    std::string shown = c.text;
    if (c.whole && extents.x_advance > c.rect.w && c.rect.w > 0) {
        cairo_set_font_size(cr, c.size * c.rect.w / extents.x_advance * 0.98);
        cairo_text_extents(cr, shown.c_str(), &extents);
    }
    for (std::string head = c.text; !c.whole && extents.x_advance > c.rect.w && !head.empty();) {
        // One character less: the whole of its UTF-8 bytes
        while (!head.empty() && (static_cast<unsigned char>(head.back()) & 0xC0) == 0x80) head.pop_back();
        if (!head.empty()) head.pop_back();
        shown = head + "\xE2\x80\xA6";
        cairo_text_extents(cr, shown.c_str(), &extents);
    }
    if (!c.whole && extents.x_advance > c.rect.w) return;
    cairo_font_extents_t font;
    cairo_font_extents(cr, &font);
    double x = c.rect.x;
    if (c.align == Align::Center) x += (c.rect.w - extents.x_advance) / 2;
    if (c.align == Align::Right) x += c.rect.w - extents.x_advance;
    cairo_move_to(cr, x, c.rect.y + (c.rect.h + font.ascent - font.descent) / 2);
    cairo_show_text(cr, shown.c_str());
}

} // namespace

void paintWithCairo(cairo_t *cr, const DrawList &list)
{
    for (const Command &c : list.commands()) {
        cairo_new_path(cr);
        setPaint(cr, c.paint);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_width(cr, c.width);
        switch (c.kind) {
        case Command::Kind::FillRect:
            roundRect(cr, c.rect, c.radius);
            cairo_fill(cr);
            break;
        case Command::Kind::StrokeRect:
            roundRect(cr, c.rect, c.radius);
            cairo_stroke(cr);
            break;
        case Command::Kind::FillCircle:
            cairo_arc(cr, c.center.x, c.center.y, c.radius, 0, 2 * kPi);
            cairo_fill(cr);
            break;
        case Command::Kind::Arc:
            if (c.sweep > 0)
                cairo_arc(cr, c.center.x, c.center.y, c.radius, c.start, c.start + c.sweep);
            else
                cairo_arc_negative(cr, c.center.x, c.center.y, c.radius, c.start, c.start + c.sweep);
            cairo_stroke(cr);
            break;
        case Command::Kind::Line:
            cairo_move_to(cr, c.from.x, c.from.y);
            cairo_line_to(cr, c.to.x, c.to.y);
            cairo_stroke(cr);
            break;
        case Command::Kind::Text: text(cr, c); break;
        }
    }
}
