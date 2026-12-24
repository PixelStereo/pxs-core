#pragma once
// The widgets of several numbers at once: the pad of balls, the row of sliders, the envelope and the curve.
#include <pxs/ui/controls.h>

#include <pxs/core/timeline/timeline.h>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace pxs::ui {

// The colour of the i-th of several things
Color hueColor(std::size_t i);

// A pad of balls: every finger takes the nearest free ball and moves it. One gesture from the first finger down to the last up.
class PointsPad : public Control
{
public:
    static constexpr std::size_t kMax = 16;
    struct Ball {
        double x = 0.5, y = 0.5;
        double minX = 0, maxX = 1, minY = 0, maxY = 1;
        std::optional<Color> color;
    };

    std::string label;
    std::vector<Ball> balls;
    std::function<void(std::size_t)> onBallUp; // a finger let go of that ball
    bool follow = false; // a ball in a hand is where it is set, not under the finger: a physics brings it there

    std::size_t changed() const { return m_changed; } // the ball the last Update is about
    bool held(std::size_t ball) const;
    Point at(std::size_t ball) const;                 // where it is drawn
    void set(std::size_t ball, double x, double y);   // from outside: a ball in a hand stays with the hand, unless `follow`

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool release(Modifiers m = {}) override;
    bool cancel() override;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Cross; }
    Rect dragRect() const override { return body(label); }
    void put(std::size_t ball, Point p);
    std::map<int, std::size_t> m_held; // pointer -> ball
    std::vector<Ball> m_before;
    std::uint32_t m_touched = 0; // the balls this gesture moved, one bit each
    std::size_t m_changed = 0;
};

// A row of sliders: a finger drawn across them sets each one it passes
class MultiSlider : public Control
{
public:
    static constexpr std::size_t kMax = 32;
    static constexpr double kGap = 3;

    std::string label;
    double min = 0, max = 1, step = 0.01;
    std::vector<double> values;
    bool horizontal = false; // bars lying down, one under the other

    Rect barRect(std::size_t i) const;
    std::size_t current() const { return m_current; } // the bar of the keyboard

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    bool wheel(Point p, double steps, Modifiers m = {}) override; // the bar under the pointer
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return horizontal ? Cursor::Horizontal : Cursor::Vertical; }
    Rect dragRect() const override { return body(label); }
    void restore() override { values = m_before; }
    void apply(Point p);
    double snapped(double fraction) const;
    std::vector<double> m_before;
    std::size_t m_current = 0;
    int m_last = -1;
    double m_lastFraction = 0;
};

// An envelope: attack, decay and release in seconds up to `seconds`, sustain 0..1, each by its own handle
class AdsrEditor : public Control
{
public:
    static constexpr double kSlot = 0.28, kHold = 0.72, kPad = 16, kReach = 48;

    std::string label;
    double seconds = 2;
    std::array<double, 4> values{0.05, 0.2, 0.7, 0.4};

    std::array<Point, 4> handles() const;

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Cross; }
    Rect dragRect() const override { return body(label); }
    void restore() override { values = m_before; }
    void apply(Point p);
    double top() const { return seconds > 0 ? seconds : 2; }
    Rect area() const;
    std::array<double, 4> m_before{};
    int m_grab = -1;
    int m_current = 0; // the handle of the keyboard
};

// A curve drawn by its keys, t and v in 0..1, read as timelines read it. A drag moves a key (the ends only up and down), a press
// on an empty place adds one (with the curve of the segment it splits), a double click removes one. A Bézier segment shows its two
// handles: a dragged one turns the other one of its key with it (the curve stays smooth there) unless Alt; a double click on a
// handle makes its key's handles automatic again.
class CurveEditor : public Control
{
public:
    static constexpr double kReach = 28, kHandleReach = 22;

    std::string label;
    std::vector<core::timeline::Key> keys = straight(); // a line from (0, 0) to (1, 1)

    int selected() const { return m_selected; }
    Point at(std::size_t key) const;
    bool setCurve(int curve); // from the selected key to the next: an easing (0 to 5), kBezier or kHold
    bool automaticHandles();  // of the selected key
    // The handle towards the next key (out) or from the previous one, where it is drawn; empty when that segment is no Bézier
    std::optional<Point> handleAt(std::size_t key, bool out) const;

    bool press(Point p, Modifiers m = {}) override;
    bool move(Point p, Modifiers m = {}) override;
    bool doubleClick(Point p, Modifiers m = {}) override;
    bool key(Key k, Modifiers m = {}) override;
    void paint(const Theme &theme, DrawList &out) const override;

private:
    Cursor dragCursor() const override { return Cursor::Cross; }
    Rect dragRect() const override { return body(label); }
    static std::vector<core::timeline::Key> straight()
    {
        std::vector<core::timeline::Key> k(2);
        k[1].t = k[1].v = 1;
        return k;
    }
    void restore() override;
    int nearest(Point p) const;
    void place(int key, double t, double v);
    void dragHandle(Point p, bool alone);
    int handleUnder(Point p, bool *out) const; // the key whose handle is there, -1: none closer than a key
    std::vector<core::timeline::Key> m_before;
    int m_selected = -1;
    int m_handle = -1; // the key whose handle is in the hand
    bool m_out = false;
};

} // namespace pxs::ui
