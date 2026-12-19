#pragma once
// The presentation controllers: state, interaction and drawing of each widget, without a toolkit. The host gives them its
// bounds and normalized events, and replays what paint() describes. Text entry, focus traversal and accessibility stay the host's.
#include <pxs/core/tree/display_range.h>
#include <pxs/ui/draw.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::ui {

struct Modifiers {
    bool fine = false; // Shift
    bool alt = false;  // the second value of a control (the spread of a knob)
};

enum class Key { Left, Right, Up, Down, Reset, Escape };

// One gesture is Begin, any number of Update, then End or Cancel: an application's undo step
enum class Edit { Begin, Update, End, Cancel };

// The pointer the host should show
enum class Cursor { Default, Vertical, Horizontal, Cross, Text };

// A value held elsewhere. Bound, a control keeps no copy of it: it reads it when it needs it and writes what is edited.
struct Binding {
    std::function<double()> get;
    std::function<void(double)> set;
};

// One number of a control: its range, how it is shown, and where it is held
class Number
{
public:
    core::tree::DisplayRange range;
    double skew = 1; // above 1, more of the travel goes to the low end
    double defaultValue = 0;
    int decimals = 2;
    bool whole = false;
    bool rounded = true; // an edit is rounded to the decimals shown (a whole number always is)
    std::string suffix;
    Binding binding;

    void setRange(double min, double max); // an empty or non-finite range is made one unit wide
    double value() const;
    void setValue(double v); // from outside: clamped, never signalled; non-finite values are ignored
    bool edit(double v);     // from the user: clamped, rounded if asked; true when it changed

    double toTravel(double v) const;   // 0..1 along the control
    double fromTravel(double t) const;
    std::string text() const;
    bool parse(std::string_view typed, double &out) const; // a number, with or without the suffix

private:
    double m_value = 0;
};

class Control
{
public:
    std::function<void(Edit)> onEdit; // after the value has been written
    bool enabled = true;
    bool readOnly = false;
    bool hovered = false, focused = false; // what the host knows of the pointer and the keyboard

    virtual ~Control() = default;

    void setBounds(Rect r) { m_bounds = r; }
    Rect bounds() const { return m_bounds; }
    bool isEditing() const { return m_editing; }

    // Each returns true when it used the event. Coordinates are in the space of bounds().
    virtual bool press(Point p, Modifiers m = {}) = 0;
    virtual bool move(Point p, Modifiers m = {}) = 0;
    bool release();
    virtual bool doubleClick(Point p, Modifiers m = {}) = 0;
    virtual bool key(Key k, Modifiers m = {}) = 0;
    bool cancel(); // Escape, a lost pointer: back to what it was

    virtual void paint(const Theme &theme, DrawList &out) const = 0;

    // The pointer at p: the text one over a value that can be typed, the drag one over what can be dragged
    Cursor cursor(Point p) const;
    // Where a value is typed (empty: the control takes no text), and what was typed there
    virtual Rect textRect() const { return {}; }
    virtual bool commitText(std::string_view) { return false; }

protected:
    bool editable() const { return enabled && !readOnly; }
    bool movable(Point p); // during a gesture; one whose control is no longer editable is cancelled
    void begin();
    void update() const;
    void end();
    virtual void restore() = 0;
    virtual Cursor dragCursor() const = 0;
    virtual Rect dragRect() const = 0;
    bool commitNumber(Number &n, std::string_view typed);
    Rect m_bounds;

private:
    bool m_editing = false;
};

// A dial with its caption and value under it. Dragged upwards; Alt drags the spread.
class RangeKnob : public Control
{
public:
    static constexpr double kPixelsForRange = 150;

    RangeKnob() { value.rounded = false; } // the dial keeps full precision, as in pxs-qt

    std::string label;
    Number value;
    bool hasSpread = false;

    double spread() const { return m_spread; }
    void setSpread(double fraction); // 0..1, from outside
    bool commitText(std::string_view typed) override { return commitNumber(value, typed); }
    Rect textRect() const override { return readoutRect(); }

    Rect dialRect() const;
    Rect readoutRect() const;

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool doubleClick(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Vertical; }
    Rect dragRect() const override { return dialRect(); }
    void restore() override;
    bool editSpread(double f);
    Point m_press;
    double m_pressTravel = 0, m_pressValue = 0, m_spread = 0, m_pressSpread = 0;
    bool m_dragSpread = false;
};

// One number on a bar, its caption at the left and its value at the right. A press jumps to the value, a drag follows.
class Slider : public Control
{
public:
    std::string label;
    Number value;
    double origin = 0;          // where the fill starts
    int ticks = 0;              // divisions drawn on the bar (0: none)
    std::vector<double> snaps;  // values that catch the pointer
    double readoutWidth = 72;

    bool commitText(std::string_view typed) override { return commitNumber(value, typed); }
    Rect textRect() const override { return readoutRect(); }
    Rect trackRect() const;
    Rect readoutRect() const;

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool doubleClick(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Horizontal; }
    Rect dragRect() const override { return trackRect(); }
    void restore() override;
    double readoutRoom() const;
    double valueAt(double x) const;
    double m_pressValue = 0;
};

// Two numbers on a square, x to the right and y upwards
class XYPad : public Control
{
public:
    XYPad();
    std::string label;
    Number x, y;

    Rect areaRect() const;

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool doubleClick(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Cross; }
    Rect dragRect() const override { return areaRect(); }
    void restore() override;
    void drag(Point p);
    double m_pressX = 0, m_pressY = 0;
};

} // namespace pxs::ui
