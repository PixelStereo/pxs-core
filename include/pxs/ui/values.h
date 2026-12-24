#pragma once
// The widgets of one number on a page: the faders and the stepper set it; the readout, the meter, the graph and the LED show it.
#include <pxs/ui/controls.h>

#include <vector>

namespace pxs::ui {

// The finger puts the level where it is. Slab: the whole bounds is the fader. Slim: a track and a cap.
class Fader : public Control
{
public:
    enum class Style { Slab, Slim };
    static constexpr double kSlimInset = 14; // the cap's travel stops that far from the ends

    std::string label;
    Number value;
    Style style = Style::Slab;
    bool vertical = false;
    bool showValue = false; // the number drawn on the fader: a tile too narrow for a header
    bool spring = false;    // let go of, it goes back to its default: a pitch bend

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool release(Modifiers m = {}) override;
    bool doubleClick(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    bool wheel(Point p, double steps, Modifiers m = {}) override;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    void restore() override { value.setValue(m_pressValue); }
    Cursor dragCursor() const override { return vertical ? Cursor::Vertical : Cursor::Horizontal; }
    Rect dragRect() const override { return body(label); }
    void apply(Point p, double speed);
    double travelAt(Point p) const;
    double m_pressValue = 0, m_at = 0, m_fineTravel = 0;
    double m_speed = 1;
    int m_end = 0; // the end of the range the hand is against: -1, 0, 1
protected:
    const std::string &captionText() const override { return label; }
    std::vector<Number *> numbers() override { return {&value}; }

};

// - value +. A button held repeats; the whole hold is one gesture. The value can be typed.
class Stepper : public Control
{
public:
    static constexpr double kRepeatDelay = 0.42, kRepeatPeriod = 0.07;
    static constexpr double kPixelsPerStep = 6; // dragging the number

    std::string label;
    Number value;

    Rect minusRect() const;
    Rect plusRect() const;
    double stepSize() const; // the number's step, or the last decimal shown

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    bool tick(double dt) override;
    bool animating() const override { return isEditing() && m_direction != 0; }
    Rect textRect() const override;
    bool commitText(std::string_view typed) override { return commitNumber(value, typed); }
    bool wheel(Point p, double steps, Modifiers m = {}) override;
    Cursor cursor(Point p) const override;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    void restore() override { value.setValue(m_pressValue); }
    bool step(int direction);
    double m_pressValue = 0, m_held = 0, m_next = 0, m_base = 0, m_dragFrom = 0, m_speed = 1;
    int m_direction = 0;
protected:
    const std::string &captionText() const override { return label; }
    std::vector<Number *> numbers() override { return {&value}; }

};

// The number, or a text in its place (the name of a choice)
class Readout : public Control
{
public:
    std::string label;
    Number value;
    std::string text; // shown instead of the number when not empty

    void paint(const Theme &theme, DrawList &out) const override;
};

// A level and the peak it reached, which falls back
class Meter : public Control
{
public:
    static constexpr double kFall = 0.6; // of the range per second

    std::string label;
    Number value;
    bool vertical = true;

    double level() const { return value.toTravel(value.value()); }
    double peak() const { return m_peak > level() ? m_peak : level(); }
    bool tick(double dt) override;
    bool animating() const override { return true; } // the level may move at any time
    void paint(const Theme &theme, DrawList &out) const override;

private:
    double m_peak = 0, m_shown = -1;
};

// The number over the last seconds
class Graph : public Control
{
public:
    static constexpr std::size_t kSamples = 120;
    static constexpr double kPeriod = 0.1;

    std::string label;
    Number value;

    const std::vector<double> &history() const { return m_history; } // 0..1, oldest first
    bool tick(double dt) override;
    bool animating() const override { return true; }
    void paint(const Theme &theme, DrawList &out) const override;

private:
    std::vector<double> m_history;
    double m_due = 0;
};

// The header of a group of tiles: its name in capitals over a line
class Section : public Control
{
public:
    std::string label;

    void paint(const Theme &theme, DrawList &out) const override;
};

// Lit while its value is half or more; flash() lights it for a moment (a signal that carries no value)
class Led : public Control
{
public:
    static constexpr double kFlash = 0.15;

    std::string label;
    Number value;

    bool lit() const { return m_flash > 0 || value.toTravel(value.value()) >= 0.5; }
    void flash() { m_flash = kFlash; }
    bool tick(double dt) override;
    bool animating() const override { return m_flash > 0; }
    void paint(const Theme &theme, DrawList &out) const override;

private:
    double m_flash = 0;
};

// A recall's wall-clock progress. The inset line distinguishes the wait
// from the active fade, even when the value itself is constant.
class FadeProgress final : public Control {
public:
    double elapsed = 0, delay = 0, duration = 0;
    void paint(const Theme &theme, DrawList &out) const override;
};

} // namespace pxs::ui
