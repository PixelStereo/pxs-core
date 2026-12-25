#pragma once
// A control: a value the operator makes (a slider, a switch, a selector, a button, a color, an envelope, a row of sliders, a pad with
// several points, some words) or a view of a parameter of the application it belongs to, shown on a page that a phone, a tablet or a
// window can lay out and play. The model is the same in every Pixel Stereo application: its kinds, its JSON, where it sits on the page.
// The application gives the page its controls and takes what is set on it.
//
// A control that is a view of a parameter (boundParam) has no value of its own: the application reads it from the parameter and sets the
// parameter itself. The others keep their value here. Text is UTF-8; JSON is text, read whole or not at all (what is of the wrong type
// is the default, a number outside its bounds is brought within them).
#include <pxs/core/interaction/interaction.h>
#include <pxs/core/physics/physics.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pxs::core::controls {

inline constexpr int kFiltersMax = 8; // stages on one tile

// What moves a control's numbers, as in Lemur: Interpolate (the value glides to where the hand is) or Mass-Spring (it is attracted to the
// finger and, when the finger lets go, goes on with the push it gave: thrown, it bounces on the walls; with a tension, it is pulled to where
// the finger last was and settles there after some bounces: friction slows it, the walls bounce it). All of it in the 0..1 of each number's
// range. The physics itself is physics::Settings; this adds how a control saves it
struct Physics : physics::Settings {
    bool home = false; // let go of, its numbers go back to the control's default, not to where the finger last was
    std::string toJson() const;
    void apply(std::string_view json); // each setting that is a finite number, within its range
};

// What a tile's filters did to the last value set: the value that came in, and the value after each stage (0..1 of the tile's range)
struct FilterTrace {
    double in = 0;
    std::vector<double> stages;
};

// One of the parameters a control sends to when it is a macro (Control::targets): the control's value (0 to 1 of its own range) goes through
// a curve to this parameter's own range, `outMin` where the control is at its lowest and `outMax` at its highest (outMin above outMax:
// inverted). A Pad sends its X to the targets of axis 0 and its Y to those of axis 1
struct Target {
    std::uint64_t scope = 0;
    std::string path;
    double outMin = 0, outMax = 1;
    double curve = 1; // 1 linear, above 1 fine at the low end, below 1 fine at the high end (the same as a slider's gesture)
    int axis = 0;
    std::string label; // derived, not kept: where it is, for the page to show (the application tells)
};

// A ball of a Points control: where its X and Y go (OSC addresses on the control's device: empty, it is only on the page), the range of
// each, its name, its color and its physics
struct Ball {
    std::string name, px, py, accent;
    double minX = 0, maxX = 1, minY = 0, maxY = 1;
    Physics physics;
    bool own = false; // the ball has a physics of its own, over the control's (which is for all its balls)
    static std::string cleanAddress(const std::string &address); // empty, or an OSC address of less than 200 bytes
    std::string toJson() const;
    void apply(std::string_view json);
};

struct Control {
    enum class Kind { Slider = 0, Toggle, Choice, Button, Color, Pad, Group, Adsr, Multi, Points, Text };
    static constexpr int kKindCount = 11;
    static constexpr int kGridColumns = 12, kGridRowsMax = 400; // the remote page's grid
    static constexpr int kTargetsMax = 32;
    static constexpr int kTextMax = 4096; // characters
    static constexpr int kMultiMax = 32;
    static constexpr int kPointsMax = 16;
    static constexpr const char *const kAdsrKeys[4] = {"attack", "decay", "sustain", "release"};

    std::uint64_t id = 0;
    std::string name = "Control";
    std::string key; // its address, control/<key>: derived from the name and unique among the controls
    Kind kind = Kind::Slider;
    std::uint64_t group = 0; // the Group that holds it (0: the page)
    int span = 1;            // the columns it takes in its group (1..4)
    // Its place on the remote page (a 12-column grid of square cells; the page is its top-level Group, or the first page for what is not in
    // one): x, y, w, h in cells. w = 0: not placed yet, the page flows it where it fits
    int gx = 0, gy = 0, gw = 0, gh = 0;
    // How the remote page draws it (the tile's own settings): a widget among those of its kind ("": the default one), the curve of its
    // gesture (a Slider: 1 linear, above 1 fine at the low end, below 1 fine at the high end) and its accent color ("#rrggbb")
    std::string widget, accent;
    double curve = 1;
    // The filters of what a Slider or a Toggle sends: the stages of an interaction's chain, in their order. Empty: none
    std::vector<interaction::Stage> filters;
    Physics physics; // Slider, Pad, Multi: what moves its numbers (a Points control has one for each ball)
    // A macro: a Slider, a Toggle, a Button or a Pad that has a value of its own and sends it to several parameters, each in its own range
    // and with its own curve. Not a view: nothing is read back from the parameters
    std::vector<Target> targets;
    int feedback = -1; // a macro: which of its targets gives the value the tile shows (the application reads it back); -1: none
    // A view of a parameter: where it is (the application's own scope: a layer, a device; 0: the application's own) and its address there.
    // The control has no value of its own: it shows the parameter and sets it, so that a change made anywhere shows on the page too
    std::uint64_t boundScope = 0;
    std::string boundParam;
    std::string boundParam2; // a Pad that is a view of two parameters: the second one (its Y); the pad is 0..1 on both axes
    // A Slider that is a view of a physics setting of another control (friction, attraction, tension, wall, rate; a ball of a Points
    // control: "2.friction"): it has no value of its own, it shows the setting and sets it
    std::uint64_t physTarget = 0;
    std::string physKey;
    bool canReset = false;  // derived, not kept: what it is a view of announces a DEFAULT_VALUE; the tile shows a reset button
    bool ownRange = false;  // a view of a parameter whose range (Min, Max, Step) is the tile's own, set by the operator
    bool readOnly = false;  // what it shows cannot be set (a parameter that is only read)
    bool signal = false;    // what it shows is a signal the device emits (no value of its own): shown, never set
    std::string boundLabel; // where it comes from, for the page to show on the tile ("Device:/layer.1/opacity")
    int columns = 2;        // Group: how many columns it lays its controls out in (1..4)
    double min = 0, max = 1, step = 0.01; // Slider, Pad (both axes)
    std::string unit;                     // Slider: " %", " Hz", " s"
    double def = 0;                       // Slider, Pad: where a reset goes
    std::vector<std::string> choices;     // Choice: its names (also its keys: renaming one renames what was set)
    std::string text;                     // Text: its words
    // Its value: a slider's number, a switch's 0 / 1, a choice's index, a button's 0 / 1 (1 while it is held down)
    double value = 0;
    double value2 = 0;                    // Pad: Y (value is X)
    std::array<double, 3> rgb{{1, 1, 1}}; // Color
    // Adsr: an envelope's four numbers, control/<key>/attack, decay, sustain (0..1) and release; the times in seconds up to `max`
    std::array<double, 4> adsr{{0.05, 0.2, 0.7, 0.4}};
    // Multi: a row of sliders in one control (2..32), each of the range min..max; control/<key>/1, /2…
    int count = 8;
    std::vector<double> multi;
    // Points: a pad with several points (1..16), each an X and a Y within min..max; control/<key>/p1/x, /p1/y, /p2/x…; `count` is how many
    std::vector<std::array<double, 2>> points;
    // Points, from an application that gives them each a place of their own (an explorer): one ball for each point, with its addresses,
    // range, color and physics. Empty: the points are plain, all in min..max
    std::vector<Ball> balls;

    // What a remote page may ask for: a short word of letters, a color in #rrggbb; anything else is the default
    static std::string cleanWidget(const std::string &widget);
    static std::string cleanAccent(const std::string &accent);
    // The numbers a parameter can be driven from: {label, path after control/<key> ("" : the control itself)}. Not the switches, the
    // buttons, the choices, the colors or the groups
    std::vector<std::pair<std::string, std::string>> numberSources() const;
    // A view of parameters: a parameter, or a Points control (whose balls give theirs)
    bool macro() const { return !targets.empty(); }
    bool bound() const { return !boundParam.empty() || (kind == Kind::Points && boundScope != 0); }
    std::vector<std::string> boundPaths() const; // every address this control reads and sets
    // The range of a point's X and Y (a ball has its own): minX, maxX, minY, maxY
    std::array<double, 4> pointRange(std::size_t i) const;
    const Physics &physicsOf(std::size_t point) const { return point < balls.size() && balls[point].own ? balls[point].physics : physics; }
    bool physical() const { return kind == Kind::Slider || kind == Kind::Pad || kind == Kind::Multi || kind == Kind::Points; }
    bool moving() const;                           // some of its numbers have a physics
    static const char *kindKey(Kind k);            // as saved: "slider", "toggle"…
    static Kind kindFromKey(std::string_view key); // an unknown key: a Slider
    static const char *kindName(Kind k);           // "Slider", "Selector", "2D Slider"…
    double clamped(double v) const;                // the value kept within what the control takes (a number that is not finite: its value)
    // Its values as numbers, to see what changed (a Text: its hash and its size)
    std::vector<double> numbers() const;

    // As saved (a JSON object)
    std::string toJson() const;
    static Control fromJson(std::string_view json);
    // What a page may change of a control (its tile's settings), kept within bounds: its name, widget, accent, and for the numbers their
    // count, range, step, unit and curve. Anything else it sends is ignored
    void applyProps(std::string_view json);
    // The control as the page is told of it: its definition and its value now (a value is a number, or an array for a color, a pad, an
    // envelope, a row of sliders, the points of a pad)
    std::string wireJson() const;
};

// ---- the filters of a tile

// Every stage valid, its settings within their range, at most kFiltersMax of them (what an editor sent, or a file held)
std::vector<interaction::Stage> cleanFilters(const std::vector<interaction::Stage> &stages);
// The stages of a JSON array: the objects that are stages, at most kFiltersMax
std::vector<interaction::Stage> filtersFromJson(std::string_view json);
std::string filtersToJson(const std::vector<interaction::Stage> &stages); // a JSON array
bool anyFilterOn(const std::vector<interaction::Stage> &stages);          // one of them is on
// What the page needs to draw the editor: the filters by group (key, name, what it does, its settings), the operations of Math, and the
// curves of Curve (a JSON object)
std::string filterCatalog();

} // namespace pxs::core::controls
