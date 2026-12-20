#include "cairo_painter.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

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
    for (const auto &[at, colour] : paint.stops) addStop(p, at, colour);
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

double advance(cairo_t *cr, const std::string &s)
{
    cairo_text_extents_t e;
    cairo_text_extents(cr, s.c_str(), &e);
    return e.x_advance;
}

void dropLast(std::string &s) // one character, all its UTF-8 bytes
{
    while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
    if (!s.empty()) s.pop_back();
}

// The longest start of `s` that fits, with an ellipsis when something was left out
std::string elided(cairo_t *cr, const std::string &s, double width, bool more)
{
    if (!more && advance(cr, s) <= width) return s;
    std::string head = s;
    while (!head.empty() && advance(cr, head + "\xE2\x80\xA6") > width) dropLast(head);
    return advance(cr, head + "\xE2\x80\xA6") > width ? std::string() : head + "\xE2\x80\xA6";
}

void text(cairo_t *cr, const Command &c)
{
    cairo_select_font_face(cr, "Helvetica Neue", CAIRO_FONT_SLANT_NORMAL,
                           c.weight == Weight::Bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, c.size);
    if (c.rect.w <= 0) return;
    // The lines: the text's own, then wrapped at spaces while there is room for more
    std::vector<std::string> lines;
    std::string rest = c.text;
    bool more = false;
    while (static_cast<int>(lines.size()) < c.lines) {
        std::string line = rest.substr(0, rest.find('\n'));
        const bool last = static_cast<int>(lines.size()) + 1 == c.lines;
        while (!last && advance(cr, line) > c.rect.w && line.rfind(' ') != std::string::npos) line.erase(line.rfind(' '));
        lines.push_back(line);
        rest.erase(0, std::min(rest.size(), line.size() + 1));
        if (rest.empty()) break;
    }
    more = !rest.empty() && c.lines > 1;
    if (c.whole) {
        const double wide = advance(cr, lines.front());
        if (wide > c.rect.w) cairo_set_font_size(cr, c.size * c.rect.w / wide * 0.98);
    } else {
        for (std::size_t i = 0; i < lines.size(); ++i) lines[i] = elided(cr, lines[i], c.rect.w, more && i + 1 == lines.size());
    }
    cairo_font_extents_t font;
    cairo_font_extents(cr, &font);
    const double height = font.ascent + font.descent;
    double y = c.rect.y + (c.rect.h - height * static_cast<double>(lines.size())) / 2 + font.ascent;
    for (const std::string &line : lines) {
        double x = c.rect.x;
        if (c.align == Align::Center) x += (c.rect.w - advance(cr, line)) / 2;
        if (c.align == Align::Right) x += c.rect.w - advance(cr, line);
        cairo_move_to(cr, x, y);
        cairo_show_text(cr, line.c_str());
        y += height;
    }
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
        case Command::Kind::Path:
            if (c.points.empty()) break;
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            cairo_move_to(cr, c.points.front().x, c.points.front().y);
            for (const Point &p : c.points) cairo_line_to(cr, p.x, p.y);
            if (c.width > 0)
                cairo_stroke(cr);
            else
                cairo_fill(cr);
            break;
        case Command::Kind::ClipPush:
            cairo_save(cr);
            roundRect(cr, c.rect, c.radius);
            cairo_clip(cr);
            break;
        case Command::Kind::ClipPop: cairo_restore(cr); break;
        }
    }
}
