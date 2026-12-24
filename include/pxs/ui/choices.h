#pragma once
// Switches, choices, buttons and words.
#include <pxs/ui/controls.h>

#include <string>
#include <vector>

namespace pxs::ui {

// On or off: it flips as the finger goes down. The value is 0 or 1.
class Toggle : public Control
{
public:
    std::string label;
    Number value;

    bool on() const { return value.value() >= 0.5; }
    bool press(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Hand; }
    Rect dragRect() const override { return m_bounds; }
    void flip();
protected:
    std::vector<Number *> numbers() override { return {&value}; }

};

// One of several, all shown. The value is the index. Too many for the bounds: they scroll under the finger.
class ChoiceButtons : public Control
{
public:
    static constexpr double kGap = 6;

    std::string label;
    std::vector<std::string> choices;
    Number value;

    int selected() const;
    std::vector<Rect> rects() const; // one for each choice, scrolled
    bool choose(int index);
    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool release(Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    bool wheel(Point p, double steps, Modifiers m = {}) override; // scrolls
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Hand; }
    Rect dragRect() const override { return body(label); }
    void restore() override { m_scroll = m_pressScroll; }
    double contentHeight() const;
    double m_scroll = 0, m_pressScroll = 0, m_pressY = 0;
    int m_under = -1; // the choice the finger went down on
    bool m_dragged = false;
protected:
    const std::string &captionText() const override { return label; }
    std::vector<Number *> numbers() override { return {&value}; }

};

// The current choice; a press asks the host for its menu, which answers with choose()
class ChoiceMenu : public Opener
{
public:
    std::string label;
    std::vector<std::string> choices;
    Number value;

    int selected() const;
    bool choose(int index);
    bool key(Key k, Modifiers m = {}) override;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Hand; }
    Rect dragRect() const override { return body(label); }
    bool hit(Point p) const override { return body(label).contains(p); }
    void open() override
    {
        if (onRequest) onRequest(Request::Menu);
    }
protected:
    const std::string &captionText() const override { return label; }
    std::vector<Number *> numbers() override { return {&value}; }

};

// Down while the finger is on it; with `tap`, up again shortly after the finger left. The value is 0 or 1.
class PushButton : public Control
{
public:
    static constexpr double kTap = 0.09;

    std::string label;
    Number value;
    bool tap = false;

    bool down() const { return value.value() >= 0.5; }
    bool press(Point p, Modifiers m = {}) override;
    bool release(Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    bool tick(double dt) override;
    bool animating() const override { return m_releasing > 0; }
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Hand; }
    Rect dragRect() const override { return body(label); }
    void restore() override;
    void lift();
    double m_releasing = 0;
};

// Words: shown, and for a field typed by the hand (in place, or by the host on Request::Text)
class TextBox : public Opener
{
public:
    static constexpr std::size_t kMax = 4096; // bytes

    std::string label;
    std::string text;
    bool field = true;
    std::function<void(const std::string &)> onText; // what the hand wrote

    Rect textRect() const override;
    bool commitText(std::string_view typed) override;
    std::string entryText() override { return text; }
    void paint(const Theme &theme, DrawList &out) const override;

private:
    bool hit(Point p) const override { return textRect().contains(p); }
    void open() override
    {
        if (onRequest) onRequest(Request::Text);
    }
};

} // namespace pxs::ui
