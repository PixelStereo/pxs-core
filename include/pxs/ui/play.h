#pragma once
// The widgets a show is played with: a range, an angle, an endless wheel, steps, pads, piano keys, a tempo, a button that asks to
// be held.
#include <pxs/ui/controls.h>

#include <algorithm>
#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::ui {

// Two numbers on one bar, the low one never above the high one. A handle is dragged alone, the bar between them takes both; a
// press outside brings the nearest one there.
class RangeSlider : public Control
{
public:
    enum class Part { Low, High, Both };
    static constexpr double kInset = 14, kReach = 16; // the ends of the travel; how close a handle is taken

    std::string label;
    Number low, high;
    double minSpan = 0; // they stay that far apart
    bool vertical = false;

    RangeSlider() { setRange(0, 1); }
    void setRange(double min, double max); // of both; the defaults are its two ends
    void set(double lo, double hi);        // from outside, in either order
    Point at(Part part) const;             // where a handle is drawn
    Part current() const { return m_part; }

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool doubleClick(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override; // along the bar: moves; across: the other handle
    bool wheel(Point p, double steps, Modifiers m = {}) override;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return vertical ? Cursor::Vertical : Cursor::Horizontal; }
    Rect dragRect() const override { return body(label); }
    void restore() override;
    double travelAt(Point p) const;
    Part partAt(double travel) const;
    bool put(double lo, double hi); // travels
    Part m_part = Part::Low;
    double m_pressLow = 0, m_pressHigh = 0, m_baseLow = 0, m_baseHigh = 0, m_from = 0, m_last = 0, m_speed = 1;

protected:
    const std::string &captionText() const override { return label; }
    std::vector<Number *> numbers() override { return {&low, &high}; }
};

// How far a pointer turned around a point: what the two round widgets share
class Turning
{
public:
    static double turnAt(Point center, Point p); // 0..1 of a turn, from the top, clockwise
    void start(Point center, Point p) { m_at = turnAt(center, p); }
    double turned(Point center, Point p); // since the last call, -0.5..0.5 of a turn

private:
    double m_at = 0;
};

// An angle without an end: past the maximum it comes back to the minimum. The hand points where it goes.
class AngleDial : public Control
{
public:
    std::string label;
    Number value; // 0 to 360 unless told otherwise, 0 at the top

    AngleDial();
    Rect dialRect() const;
    Rect textRect() const override;
    bool commitText(std::string_view typed) override { return commitNumber(value, typed); }

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool doubleClick(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    bool wheel(Point p, double steps, Modifiers m = {}) override;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Hand; }
    Rect dragRect() const override { return dialRect(); }
    void restore() override { value.setValue(m_pressValue); }
    bool turnTo(double turn);
    Turning m_hand;
    double m_pressValue = 0, m_turn = 0;

protected:
    const std::string &captionText() const override { return label; }
    std::vector<Number *> numbers() override { return {&value}; }
};

// A wheel with no end and no range: the host reads how far it turned
class JogWheel : public Control
{
public:
    std::string label;
    double position = 0; // in turns, clockwise; what an edit changed is the difference
    int detents = 24;    // clicks of a turn: a tick is felt at each, an arrow or a notch goes one (0: neither felt nor drawn)

    Rect wheelRect() const;
    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    bool wheel(Point p, double steps, Modifiers m = {}) override;
    bool resetToDefault() override; // position 0
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Hand; }
    Rect dragRect() const override { return wheelRect(); }
    void restore() override { position = m_before; }
    Turning m_hand;
    double m_before = 0;

protected:
    const std::string &captionText() const override { return label; }
};

// Rows of steps, on or off: a drag writes what the first cell became. A sequencer, or a patch of rows into columns.
class StepGrid : public Control
{
public:
    static constexpr std::size_t kMaxRows = 32, kMaxColumns = 64;
    static constexpr double kGap = 3;

    std::string label;
    bool single = false; // at most one a column
    int playhead = -1;   // the column that plays, -1: none
    int group = 4;       // columns told apart by their shade (0: all the same)

    StepGrid() { resize(4, 16); }
    void resize(std::size_t rows, std::size_t columns); // what stays inside is kept
    std::size_t rows() const { return m_rows; }
    std::size_t columns() const { return m_columns; }
    bool on(std::size_t row, std::size_t column) const;
    void set(std::size_t row, std::size_t column, bool on); // from outside
    Rect cellRect(std::size_t row, std::size_t column) const;

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override; // the arrows go from cell to cell, Activate flips one
    void paint(const Theme &theme, DrawList &out) const override;

private:
    struct Cell {
        std::size_t row = 0, column = 0;
        bool operator==(const Cell &) const = default;
    };
    Cursor dragCursor() const override { return Cursor::Hand; }
    Rect dragRect() const override { return body(label); }
    void restore() override { m_cells = m_before; }
    Cell cellAt(Point p) const;
    bool write(Cell c);
    std::size_t m_rows = 0, m_columns = 0;
    std::vector<bool> m_cells, m_before;
    Cell m_current;
    Point m_last;
    bool m_writes = true;
};

// Keys played by several fingers, each down while a finger is on it: what the pads and the piano share. One gesture from the
// first finger down to the last up; each key that goes down or up is an Update, told by changed().
class Keys : public Control
{
public:
    std::string label;
    bool velocity = false; // the level says where the key was struck, else it is 1

    virtual std::size_t count() const = 0;
    double level(std::size_t i) const { return i < m_levels.size() ? m_levels[i] : 0; } // 0: up
    void set(std::size_t i, double level); // from outside, to light it: a key under a finger stays the finger's
    std::size_t changed() const { return m_changed; }

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool release(Modifiers m = {}) override;
    bool cancel() override; // every key up
    bool key(Key k, Modifiers m = {}) override;

protected:
    virtual int keyAt(Point p) const = 0; // -1: none
    virtual double strength(std::size_t i, Point p) const = 0;
    virtual bool glides() const = 0; // a finger that slides plays the next key
    virtual std::size_t acrossRows() const { return 1; } // how far an arrow up or down goes
    std::size_t current() const { return m_current; }
    bool held(std::size_t i) const;

private:
    Cursor dragCursor() const override { return Cursor::Hand; }
    Rect dragRect() const override { return body(label); }
    void change(std::size_t i, double level);
    void lift(int pointer);
    std::map<int, int> m_fingers; // pointer -> key, -1: beside them
    std::vector<double> m_levels;
    std::size_t m_changed = 0, m_current = 0;
};

// Rows of pads, the first at the top left
class PadGrid : public Keys
{
public:
    static constexpr std::size_t kMaxSide = 16;
    static constexpr double kGap = 6;

    std::size_t rows = 2, columns = 4;
    std::vector<std::string> names; // of the pads, in order; a missing one shows its number

    std::size_t count() const override;
    Rect padRect(std::size_t i) const;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    int keyAt(Point p) const override;
    double strength(std::size_t i, Point p) const override; // stronger towards the middle
    bool glides() const override { return false; }
    std::size_t acrossRows() const override { return std::max<std::size_t>(1, std::min(columns, kMaxSide)); }
};

// A piano: key i is the MIDI note first + i, C written on its key
class Piano : public Keys
{
public:
    int first = 48; // C3
    std::size_t keys = 25;

    std::size_t count() const override;
    static bool black(int note);
    Rect keyRect(std::size_t i) const;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    int keyAt(Point p) const override;
    double strength(std::size_t i, Point p) const override; // stronger towards the end of the key
    bool glides() const override { return true; }
};

// Beats a minute, tapped. It then beats at the tempo it holds.
class TapTempo : public Control
{
public:
    static constexpr std::size_t kTaps = 8; // the ones the tempo is the mean of
    static constexpr double kPause = 2.5;   // seconds without a tap: the next one starts over

    std::string label;
    Number value;                 // 20 to 300, 120
    std::function<double()> clock; // seconds; the steady clock when empty

    TapTempo();
    Rect keyRect() const;
    Rect textRect() const override;
    bool commitText(std::string_view typed) override { return commitNumber(value, typed); }
    void tap();

    bool press(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    bool wheel(Point p, double steps, Modifiers m = {}) override;
    bool tick(double dt) override;
    bool animating() const override { return enabled; }
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Hand; }
    Rect dragRect() const override { return keyRect(); }
    std::vector<double> m_taps;
    double m_beat = 0; // 0..1 of the current one

protected:
    const std::string &captionText() const override { return label; }
    std::vector<Number *> numbers() override { return {&value}; }
};

// What must not happen by accident: it acts once held for `seconds`. Its value is then 1 until the finger leaves. From the
// keyboard, Activate starts the wait, and Activate again or Escape stops it.
class HoldButton : public Control
{
public:
    std::string label;
    Number value;
    double seconds = 1;

    double progress() const { return m_progress; } // 0..1 of the wait
    bool fired() const { return value.value() >= 0.5; }

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override; // away from it, the wait is lost
    bool release(Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    bool tick(double dt) override;
    bool animating() const override { return m_waiting; }
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Hand; }
    Rect dragRect() const override { return m_bounds; }
    void restore() override;
    void stop();
    double m_progress = 0;
    bool m_waiting = false, m_keyboard = false;
};

} // namespace pxs::ui
