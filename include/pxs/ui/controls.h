#pragma once
// The presentation controllers: state, interaction and drawing of each widget, without a toolkit. The host gives them its
// bounds and normalized events, and replays what paint() describes. Text entry, focus traversal and accessibility stay the host's.
#include <pxs/core/physics/physics.h>
#include <pxs/core/tree/display_range.h>
#include <pxs/ui/draw.h>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pxs::ui {

struct Modifiers {
    bool fine = false; // Shift: a drag or an arrow goes ten times faster; with Alt, ten times slower
    bool alt = false;  // the second value of a control (the spread of a knob); with Shift, the slow hand
    int pointer = 0;   // which finger or button: several play a control at once
    double speed() const { return fine ? (alt ? 0.1 : 10.) : 1.; }
    bool spread() const { return alt && !fine; } // Alt alone: the second value
};

enum class Key { Left, Right, Up, Down, Reset, Escape, Activate };

// One gesture is Begin, any number of Update, then End or Cancel: an application's undo step
enum class Edit { Begin, Update, End, Cancel };

// The pointer the host should show
enum class Cursor { Default, Vertical, Horizontal, Cross, Text, Hand };

// What a touch device may make felt
enum class Haptic { Tick, Bump };

// What only the host can show: its own menu, sheet or text entry
enum class Request { Menu, ColorSheet, Text };

// A value held elsewhere. Bound, a control keeps no copy of it: it reads it when it needs it and writes what is edited.
struct Binding {
    std::function<double()> get;
    std::function<void(double)> set;
};

// The mark between a number's whole part and its decimals where one is shown, for the whole process: a host sets its user's,
// ',' or '.' (the default; anything else counts as it). A typed number takes either.
void setDecimalSeparator(char separator);
char decimalSeparator();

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
    double step = 0; // above 0, an edit lands on min + n * step
    Binding binding;

    void setStep(double step);              // and as many decimals as it needs to be written
    void setRange(double min, double max); // an empty or non-finite range is made one unit wide; forgets setLimits
    // What may be typed or set past the ends of the travel (the bar covers the useful values, the others are typed)
    void setLimits(double lowest, double highest);
    double value() const;
    void setValue(double v); // from outside: clamped, never signalled; non-finite values are ignored
    bool edit(double v);     // from the user: clamped, rounded if asked; true when it changed

    double toTravel(double v) const;   // 0..1 along the control
    double fromTravel(double t) const;
    std::string text() const;
    bool parse(std::string_view typed, double &out) const; // a number, with or without the suffix

private:
    double limited(double v) const;
    std::optional<std::pair<double, double>> m_limits; // none: the range
    double m_value = 0;
};

class Control
{
public:
    std::function<void(Edit)> onEdit; // after the value has been written
    std::function<void(Haptic)> onHaptic;
    std::function<void(Request)> onRequest;
    std::optional<Color> accent; // its own, over the theme's
    bool enabled = true;
    bool readOnly = false;
    bool hovered = false, focused = false; // what the host knows of the pointer and the keyboard
    Point pointerAt;                       // where the pointer is while hovered: the part under it lights up
    bool pressed() const { return m_pressed; } // held down without editing anything: what opens something

    virtual ~Control() = default;

    void setBounds(Rect r) { m_bounds = r; }
    Rect bounds() const { return m_bounds; }
    bool isEditing() const { return m_editing; }

    // Each returns true when it used the event. Coordinates are in the space of bounds().
    virtual bool press(Point, Modifiers = {}) { return false; }
    virtual bool move(Point, Modifiers = {}) { return false; }
    virtual bool release(Modifiers m = {});
    virtual bool doubleClick(Point, Modifiers = {}) { return false; }
    // Back to the default value: a right click, a click on the caption. True when it used the event.
    virtual bool resetToDefault();
    // The caption's row, empty without a caption: a click there resets
    Rect captionRect() const { return captionText().empty() ? Rect{} : Rect{m_bounds.x, m_bounds.y, m_bounds.w, 16}; }
    virtual bool key(Key k, Modifiers = {}) { return k == Key::Escape && cancel(); }
    virtual bool cancel(); // Escape, a lost pointer: back to what it was

    // A wheel over it: notches, positive is more
    virtual bool wheel(Point, double, Modifiers = {}) { return false; }

    // `dt` seconds have passed: true when the look changed. A host calls it at each frame while animating()
    virtual bool tick(double) { return false; }
    virtual bool animating() const { return false; }

    virtual void paint(const Theme &theme, DrawList &out) const = 0;

    // The pointer at p: the text one over a value that can be typed, the drag one over what can be dragged
    virtual Cursor cursor(Point p) const;
    // Where a value is typed (empty: the control takes no text), and what was typed there
    virtual Rect textRect() const { return {}; }
    virtual bool commitText(std::string_view) { return false; }
    // What a text entry starts from: the number as it is shown, the words of a field
    virtual std::string entryText();

protected:
    virtual const std::string &captionText() const;
    // The numbers a reset sets to their default (none: nothing to reset)
    virtual std::vector<Number *> numbers() { return {}; }

    bool editable() const { return enabled && !readOnly; }
    // During a gesture, from the pointer that began it; a control no longer editable cancels it
    bool movable(Point p, int pointer = 0);
    void begin(int pointer = 0);
    int pointer() const { return m_pointer; }
    void instant(const std::function<void()> &change); // a whole gesture at once: a key, a tap, a choice
    int notches(double steps); // whole ones, the rest kept: a trackpad sends fractions
    bool wheelKeys(double steps, Modifiers m); // as many presses of Up or Down
    void haptic(Haptic h) const
    {
        if (onHaptic) onHaptic(h);
    }
    // What is left under the caption (none: the whole bounds, the host's tile says the name)
    Rect body(const std::string &caption) const;
    void update() const;
    void end();
    virtual void restore() {}
    virtual Cursor dragCursor() const { return Cursor::Default; }
    virtual Rect dragRect() const { return {}; }
    bool commitNumber(Number &n, std::string_view typed);
    Rect m_bounds;
    bool m_pressed = false;
    double m_wheel = 0;

private:
    int m_pointer = 0;
    bool m_editing = false;
    mutable bool m_updated = false; // since instant() began
};

// What opens something (a menu, a sheet, a text entry): pressed, it waits for the finger to leave it inside; dragged away,
// nothing happens
class Opener : public Control
{
public:
    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool release(Modifiers m = {}) override;
    bool cancel() override;

protected:
    virtual bool hit(Point p) const = 0;
    virtual void open() = 0;

private:
    int m_finger = 0;
    bool m_inside = false;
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
    bool valueInside = false;       // the value written in the dial, none under it
    double travel = kPixelsForRange; // a drag of that many pixels crosses the range

    double spread() const { return m_spread; }
    void setSpread(double fraction); // 0..1, from outside
    bool commitText(std::string_view typed) override { return commitNumber(value, typed); }
    Rect textRect() const override { return readoutRect(); }

    Rect dialRect() const;
    Rect spreadRect() const; // empty without a spread; drag it, or Alt on the dial
    Rect readoutRect() const;

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool doubleClick(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    bool wheel(Point p, double steps, Modifiers m = {}) override;
    Cursor cursor(Point p) const override;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Vertical; }
    Rect dragRect() const override { return dialRect(); }
    void restore() override;
    bool editSpread(double f);
    Point m_press;
    double m_pressTravel = 0, m_pressValue = 0, m_spread = 0, m_pressSpread = 0;
    Point m_last;
    double m_baseTravel = 0, m_baseSpread = 0;
    double m_speed = 1;
    bool m_dragSpread = false;
protected:
    const std::string &captionText() const override { return label; }
    std::vector<Number *> numbers() override { return {&value}; }

};

// One number on a bar, its caption at the left and its value at the right. A press jumps to the value, a drag follows.
// Bar: one flat bar over the whole bounds, for a dense panel; the host writes the caption and the value around it.
class Slider : public Control
{
public:
    enum class Style { Row, Bar };

    std::string label; // Row
    Number value;
    Style style = Style::Row;
    std::vector<std::pair<double, Color>> gradient; // Bar: the scale it shows, 0..1 along it, the value a mark on it; none: filled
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
    bool wheel(Point p, double steps, Modifiers m = {}) override;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    double m_at = 0, m_fineTravel = 0; // where the pointer was, and the hand that is finer or faster
    double m_speed = 1;
    Cursor dragCursor() const override { return Cursor::Horizontal; }
    Rect dragRect() const override { return {trackRect().x, m_bounds.y, trackRect().w, m_bounds.h}; } // the whole row
    void paintBar(const struct Look &look, DrawList &out) const;
    double inset() const; // from an end of the bar to an end of the travel
    void restore() override;
    double readoutRoom() const;
    double valueAt(double x) const;
    double m_pressValue = 0;
protected:
    const std::string &captionText() const override { return style == Style::Bar ? Control::captionText() : label; }
    std::vector<Number *> numbers() override { return {&value}; }

};

// Two numbers on a square, x to the right and y upwards
class XYPad : public Control
{
public:
    XYPad();
    std::string label;
    Number x, y;
    double inset = 12; // between the edge and the ends of the travel
    bool round = false;  // a disc: the point stays inside it
    bool spring = false; // let go of, it goes back to its default: with round, a joystick
    // How it goes back: 0, at once; above, pulled by a spring from the speed of the hand, up to 1, where it swings the longest.
    // The gesture lasts until it rests: Updates all along, one End. Pressed on its way, it is caught.
    double inertia = 0;

    Rect areaRect() const;

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool release(Modifiers m = {}) override;
    bool doubleClick(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    bool resetToDefault() override;
    bool tick(double dt) override;
    bool animating() const override { return isEditing() && (m_flying || springs()); } // held, its speed is measured
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Cross; }
    Rect dragRect() const override { return areaRect(); }
    void restore() override;
    void drag(Point p);
    bool put(double tx, double ty); // travels
    bool springs() const { return spring && inertia > 0; }
    bool rest(); // at its default
    void land(); // caught on its way: that gesture is over
    core::physics::Body m_body; // travels
    bool m_flying = false;
    double m_pressX = 0, m_pressY = 0;
protected:
    const std::string &captionText() const override { return label; }
    std::vector<Number *> numbers() override { return {&x, &y}; }

};

} // namespace pxs::ui
