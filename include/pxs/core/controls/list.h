#pragma once
// The list of a page's controls and what is done to it: keys, groups, adding, changing, removing, moving, the values the page sets, and the
// controls that are views of a parameter (Control::boundScope / boundParam). Pure functions on a std::vector<Control>: the application owns
// the list (and its lock, and its revision) and calls these; what it drives is behind a ParameterSource (a show's parameters, a remote
// device's). Text is UTF-8.
#include <pxs/core/controls/control.h>
#include <pxs/core/tree/parameter.h> // ParamInfo
#include <pxs/core/value.h>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace pxs::core::controls {

using ParamInfo = tree::ParamInfo; // what a view of a parameter knows of it

inline constexpr int kMaxControls = 256;

// A readable key for a name, not among `taken` (index: the control's place, for a name with no letters)
using KeyFn = std::function<std::string(const std::string &name, const std::vector<std::string> &taken, int index)>;
// What a value set on a control becomes elsewhere: its address within the control ("x", "p2/y", "attack"), and the value
using Feed = std::function<void(const std::string &address, double value)>;

// What a view of a parameter reads and writes. `scope` is whose it is (a layer's id in a show, 0: the application's own)
class ParameterSource {
public:
    virtual ~ParameterSource() = default;
    virtual bool info(std::uint64_t scope, const std::string &path, ParamInfo *out) const = 0; // false: there is none there
    virtual Value value(std::uint64_t scope, const std::string &path) const = 0;               // Nil: none
    virtual bool setNumber(std::uint64_t scope, const std::string &path, double v) = 0;
    virtual bool setValue(std::uint64_t scope, const std::string &path, const Value &v) = 0;
    virtual void touched(std::uint64_t scope, const std::string &path)
    {
        static_cast<void>(scope), static_cast<void>(path);
    } // after a write that took
    // How many values came: a signal with none ("N") is seen by it
    virtual std::uint64_t received(std::uint64_t scope, const std::string &path) const
    {
        return static_cast<void>(scope), static_cast<void>(path), 0;
    }
};

// The list
const Control *find(const std::vector<Control> &list, std::uint64_t id);
Control *find(std::vector<Control> &list, std::uint64_t id);
void keyAll(std::vector<Control> &list, const KeyFn &key); // a key for each that has none
void tidyGroups(std::vector<Control> &list);               // groups within the list, spans and columns within 1..4

// What a control may be when it is added, or changed: its kind's own limits
void sanitizeNew(Control &c);
void sanitizeChange(Control &c, const Control &old);

// Edits. Each changes the list only when it returns true / a non-zero id
std::uint64_t add(std::vector<Control> &list, std::uint64_t &nextId, const Control &control, const KeyFn &key); // 0: full
struct Updated {
    bool found = false;
    bool keyChanged = false; // the name changed, the key with it
    std::string oldKey, newKey;
};
Updated update(std::vector<Control> &list, std::uint64_t id, const Control &change, const KeyFn &key);
bool remove(std::vector<Control> &list, std::uint64_t id); // what a group held goes where the group was
bool move(std::vector<Control> &list, std::uint64_t id, int to);
// x, y, w, h of each control placed, in cells of the page's grid
bool setLayouts(std::vector<Control> &list, const std::unordered_map<std::uint64_t, std::array<int, 4>> &places);

// The values the page sets (not for a view of a parameter, see setBound). False: not there, or not of that kind; each change is fed
bool setValue(std::vector<Control> &list, std::uint64_t id, double v, const Feed &feed);
bool setPoint(std::vector<Control> &list, std::uint64_t id, double x, double y, const Feed &feed);
bool setPoints(std::vector<Control> &list, std::uint64_t id, const std::vector<double> &xy, const Feed &feed);
bool setMulti(std::vector<Control> &list, std::uint64_t id, const std::vector<double> &values, const Feed &feed);
bool setAdsr(std::vector<Control> &list, std::uint64_t id, const std::array<double, 4> &adsr, const Feed &feed);
bool setColor(Control &c, double r, double g, double b, const Feed &feed); // an own color

// Views of a parameter
// A Slider on a physics setting of another control (key: "friction", "attraction", "tension", "wall", "rate"; a ball of a Points control:
// "2.friction"): not added. Empty: the control has no such setting
std::optional<Control> forPhysics(const Control &target, const std::string &key);
void fillPhysics(std::vector<Control> &list); // the value of each control that is a view of a physics setting
bool setPhysics(std::vector<Control> &list, std::uint64_t id, double value); // false: not one, or its target is gone
std::optional<Control> forParameter(const ParameterSource &source, std::uint64_t scope, const std::string &path,
                                    std::uint64_t group); // not added
// A pad that is a view of two numeric parameters (X then Y). It is 0..1 on both axes: each is mapped to its parameter's own range
std::optional<Control> forParameters(const ParameterSource &source, std::uint64_t scope, const std::string &pathX, const std::string &pathY,
                                     std::uint64_t group);
bool setBoundPoints(const Control &c, ParameterSource &source,
                    const std::vector<double> &xy);                                // a Points control: each ball's two parameters
bool setBoundPoint(const Control &c, ParameterSource &source, double x, double y); // a pad's two parameters
// A macro whose feedback is one of its targets: its value is what that target holds, taken back through the target's range and curve
void fillFeedback(Control &c, const ParameterSource &source);
void fillBound(Control &c, const ParameterSource &source);                             // its value, range, step and choices, now
bool setBound(const Control &c, ParameterSource &source, double value);                // the parameter is what is set
bool setBoundText(const Control &c, ParameterSource &source, const std::string &text); // a Text control: the words are what is set
// A macro's value (a Slider, a Toggle, a Button, or one axis of a Pad), sent to each target of that axis through its curve into its range. A
// button sends nothing when it is let go if `onRelease` is false (a scene: it sends what it was set to once). True when something was sent
bool setTargets(const Control &c, ParameterSource &source, double value, int axis = 0, bool onRelease = true);
bool setBoundColor(const Control &c, ParameterSource &source, double r, double g, double b);

} // namespace pxs::core::controls
