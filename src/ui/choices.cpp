#include <pxs/ui/choices.h>

#include "look.h"

#include <algorithm>
#include <cmath>

namespace pxs::ui {
namespace {

bool activates(Key k) { return k == Key::Activate; }

int stepOf(Key k)
{
    if (k == Key::Right || k == Key::Down) return 1;
    return k == Key::Left || k == Key::Up ? -1 : 0;
}

int indexIn(double value, std::size_t n)
{
    const double i = std::round(value);
    return i >= 0 && i < static_cast<double>(n) ? static_cast<int>(i) : -1;
}

} // namespace

// --- Toggle

void Toggle::flip()
{
    instant([&] {
        value.setValue(on() ? 0 : 1);
        update();
    });
    haptic(Haptic::Bump);
}

bool Toggle::press(Point p, Modifiers)
{
    if (!editable() || !body(label).contains(p)) return false;
    flip();
    return true;
}

bool Toggle::key(Key k, Modifiers)
{
    if (!editable() || !activates(k)) return false;
    flip();
    return true;
}

void Toggle::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Theme &t = l.theme;
    const Rect b = body(label);
    if (b.w < 16 || b.h < 10) return;
    caption(out, l, m_bounds, label);
    const bool lit = on();
    face(out, l, *this, b, std::min(kCorner, b.h / 2), lit ? Face::On : Face::Up, hovered);
    const double d = std::clamp(b.h - 4, 6., 14.);
    const Point dot{b.x + 14 + d / 2, b.center().y};
    if (lit && enabled) out.fillCircle(dot, d * 1.3, Paint::radial(dot, d * 1.3, l.accent.alpha(0.7), l.accent.alpha(0)));
    out.fillCircle(dot, d / 2, lit ? l.accent.mix(kWhite, 0.25) : t.dark);
    const Rect words{dot.x + d / 2 + 12, b.y, std::max(0., b.right() - dot.x - d / 2 - 20), b.h};
    out.text(words, lit ? "On" : "Off", b.h < 26 ? 12 : kWords, lit ? l.accent : l.muted, Align::Left, Weight::Bold);
    if (focused) ring(out, l, b, std::min(kCorner, b.h / 2));
}

// --- ChoiceButtons

int ChoiceButtons::selected() const { return indexIn(value.value(), choices.size()); }

std::vector<Rect> ChoiceButtons::rects() const
{
    std::vector<Rect> out;
    const Rect b = body(label);
    const int n = static_cast<int>(choices.size());
    if (n == 0 || b.w <= 0) return out;
    // all on one row when each gets 46 or more, else as many as fit with 74 each
    const int perRow = b.w / n >= 46 ? n : std::clamp(static_cast<int>(b.w / 74), 1, n);
    const int rows = (n + perRow - 1) / perRow;
    const double h = std::clamp((b.h - kGap * (rows - 1)) / rows, 34., 54.);
    const double w = std::max(0., (b.w - kGap * (perRow - 1)) / perRow);
    const double room = std::max(0., rows * h + (rows - 1) * kGap - b.h);
    const double scroll = std::clamp(m_scroll, 0., room);
    out.reserve(choices.size());
    for (int i = 0; i < n; ++i) {
        const int column = i % perRow, row = i / perRow;
        out.push_back({b.x + column * (w + kGap), b.y + row * (h + kGap) - scroll, w, h});
    }
    return out;
}

double ChoiceButtons::contentHeight() const
{
    const std::vector<Rect> all = rects();
    return all.empty() ? 0 : all.back().bottom() - all.front().y;
}

bool ChoiceButtons::choose(int index)
{
    if (isEditing() || !editable() || index < 0 || index >= static_cast<int>(choices.size())) return false;
    instant([&] {
        value.setValue(index);
        update();
    });
    haptic(Haptic::Tick);
    return true;
}

bool ChoiceButtons::press(Point p, Modifiers m)
{
    if (isEditing() || !editable() || !body(label).contains(p)) return false;
    const std::vector<Rect> all = rects();
    const auto it = std::find_if(all.begin(), all.end(), [&](const Rect &r) { return r.contains(p); });
    const int hit = it == all.end() ? -1 : static_cast<int>(it - all.begin());
    if (contentHeight() <= body(label).h + 0.5) return choose(hit); // nothing to scroll: chosen at once
    m_under = hit;
    m_pressY = p.y;
    m_scroll = m_pressScroll = std::clamp(m_scroll, 0., contentHeight() - body(label).h);
    m_dragged = false;
    begin(m.pointer);
    return true;
}

bool ChoiceButtons::move(Point p, Modifiers m)
{
    if (!movable(p, m.pointer)) return false;
    m_dragged = m_dragged || std::abs(p.y - m_pressY) > 8;
    if (m_dragged) m_scroll = std::clamp(m_pressScroll + m_pressY - p.y, 0., contentHeight() - body(label).h);
    return true;
}

bool ChoiceButtons::release(Modifiers m)
{
    if (!Control::release(m)) return false;
    if (!m_dragged) choose(m_under);
    return true;
}

bool ChoiceButtons::wheel(Point p, double steps, Modifiers)
{
    const Rect b = body(label);
    if (isEditing() || !editable() || !b.contains(p)) return false;
    const double room = std::max(0., contentHeight() - b.h), to = std::clamp(m_scroll - steps * 30, 0., room);
    if (to == m_scroll) return false;
    m_scroll = to;
    return true;
}

bool ChoiceButtons::key(Key k, Modifiers)
{
    if (k == Key::Escape) return cancel();
    if (isEditing() || !editable() || !stepOf(k) || choices.empty()) return false;
    const int to = std::clamp(selected() + stepOf(k), 0, static_cast<int>(choices.size()) - 1);
    if (to == selected()) return false;
    choose(to);
    // and shown, when there is room to show anything
    const std::vector<Rect> all = rects();
    if (static_cast<std::size_t>(to) >= all.size()) return true;
    const Rect b = body(label), r = all[static_cast<std::size_t>(to)];
    if (r.y < b.y) m_scroll -= b.y - r.y;
    if (r.bottom() > b.bottom()) m_scroll += r.bottom() - b.bottom();
    return true;
}

void ChoiceButtons::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect b = body(label);
    if (b.w < 16 || b.h < 10) return;
    caption(out, l, m_bounds, label);
    const std::vector<Rect> all = rects();
    out.pushClip(b.inset(-5), 0);
    const bool scrolls = contentHeight() > b.h + 0.5;
    if (scrolls) out.pushClip(b, 0);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const bool on = static_cast<int>(i) == selected();
        face(out, l, *this, all[i], std::min(kCorner, all[i].h / 2), on ? Face::On : Face::Up, hovered && all[i].contains(pointerAt));
        out.text(all[i].inset(6), choices[i], kWords, on ? l.accent : l.text, Align::Center, on ? Weight::Bold : Weight::Regular);
    }
    if (scrolls) out.popClip();
    out.popClip();
    if (focused) ring(out, l, b, kCorner);
}

// --- ChoiceMenu

int ChoiceMenu::selected() const { return indexIn(value.value(), choices.size()); }

bool ChoiceMenu::choose(int index)
{
    if (!editable() || index < 0 || index >= static_cast<int>(choices.size())) return false;
    instant([&] {
        value.setValue(index);
        update();
    });
    return true;
}

bool ChoiceMenu::key(Key k, Modifiers)
{
    if (!editable()) return false;
    if (activates(k)) {
        if (onRequest) onRequest(Request::Menu);
        return true;
    }
    return stepOf(k) && choose(selected() + stepOf(k));
}

void ChoiceMenu::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect b = body(label);
    if (b.w < 40 || b.h < 10) return;
    caption(out, l, m_bounds, label);
    face(out, l, *this, b, std::min(kCorner, b.h / 2), Face::Up, hovered || pressed());
    if (pressed()) out.strokeRect(b.inset(0.5), std::min(kCorner, b.h / 2), 1.4, l.accent);
    const int i = selected();
    if (i >= 0)
        out.text({b.x + 14, b.y, b.w - 48, b.h}, choices[static_cast<std::size_t>(i)], kWords, l.accent, Align::Left, Weight::Bold);
    // unfold: a chevron up, a chevron down
    const Point c{b.right() - 20, b.center().y};
    out.polyline({{c.x - 4, c.y - 3}, {c.x, c.y - 7}, {c.x + 4, c.y - 3}}, 1.8, l.muted);
    out.polyline({{c.x - 4, c.y + 3}, {c.x, c.y + 7}, {c.x + 4, c.y + 3}}, 1.8, l.muted);
    if (focused) ring(out, l, b, std::min(kCorner, b.h / 2));
}

// --- PushButton

bool PushButton::press(Point p, Modifiers m)
{
    if (!editable() || !body(label).contains(p)) return false;
    if (m_releasing > 0) { // still down from the last tap: that one ends, this one begins
        m_releasing = 0;
        lift();
    }
    if (isEditing()) return false;
    begin(m.pointer);
    value.setValue(1);
    update();
    haptic(Haptic::Bump);
    return true;
}

void PushButton::lift()
{
    value.setValue(0);
    update();
    end();
}

bool PushButton::release(Modifiers m)
{
    if (!isEditing() || m_releasing > 0 || m.pointer != pointer()) return false;
    if (tap)
        m_releasing = kTap;
    else
        lift();
    return true;
}

void PushButton::restore()
{
    m_releasing = 0;
    value.setValue(0);
}

bool PushButton::key(Key k, Modifiers)
{
    if (k == Key::Escape) return cancel();
    if (isEditing() || !editable() || !activates(k)) return false;
    begin();
    value.setValue(1);
    update();
    haptic(Haptic::Bump);
    m_releasing = kTap;
    return true;
}

bool PushButton::tick(double dt)
{
    if (m_releasing <= 0 || !std::isfinite(dt) || dt <= 0) return false;
    m_releasing -= dt;
    if (m_releasing > 0) return false;
    m_releasing = 0;
    lift();
    return true;
}

void PushButton::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect b = body(label);
    if (b.w < 16 || b.h < 16) return;
    caption(out, l, m_bounds, label);
    const bool lit = down();
    const double radius = std::min(kCorner, b.h / 2);
    face(out, l, *this, b, radius, lit ? Face::Down : Face::Up, hovered);
    // hold: a disc in a ring; tap: a dot and two rings around it
    const Point c = b.center();
    const Color ink = lit ? Color::rgb(0x06222a) : l.muted;
    const double r = std::min(13., std::min(b.w, b.h) * 0.3);
    out.fillCircle(c, r * 0.42, ink);
    out.arc(c, r * 0.8, 0, 2 * kPi, 2, ink);
    if (tap) out.arc(c, r * 1.2, kPi * 1.15, kPi * 0.7, 2, ink);
    if (focused) ring(out, l, b, radius);
}

// --- TextBox

Rect TextBox::textRect() const { return field && editable() ? body(label) : Rect{}; }

bool TextBox::commitText(std::string_view typed)
{
    if (!field || !editable()) return false;
    std::size_t n = std::min(typed.size(), kMax);
    while (n < typed.size() && n > 0 && (static_cast<unsigned char>(typed[n]) & 0xC0U) == 0x80U) --n; // no half a character
    instant([&] {
        text.assign(typed.substr(0, n));
        if (onText) onText(text);
    });
    return true;
}

void TextBox::paint(const Theme &theme, DrawList &out) const
{
    const Look l = look(theme, *this);
    const Rect b = body(label);
    if (b.w < 24 || b.h < 14) return;
    caption(out, l, m_bounds, label);
    const int lines = std::clamp(static_cast<int>(b.h / 18), 1, 3);
    if (!field) {
        out.paragraph(b.inset(4), text, kWords, l.accent, lines, Align::Center);
        return;
    }
    slab(out, l, b, std::min(kCorner, b.h / 2));
    rim(out, l, *this, b, std::min(kCorner, b.h / 2));
    out.paragraph({b.x + 10, b.y, b.w - 20, b.h}, text, kWords, l.text, lines);
}

} // namespace pxs::ui
