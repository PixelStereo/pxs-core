#pragma once
// Animations: numbers drawn over time and written into the application's parameters. The logic only, with no toolkit: the model (what a
// track drives, its keys or its oscillator, its filters), its JSON, and the player that moves the clock and hands the values to the
// application. Where the numbers are and how they are written is the application's (Sink).
//
//
// An animation has the transport of timeline.h (a duration, a loop mode, a speed, a clock) and tracks, each driving one address: a holder
// (a layer's id; 0: the application's own) and a path in it. A track is one of
//   - a curve: keys over the duration, each eased towards the next one (the pattern repeats when it loops);
//   - an oscillator: a wave of its own period, on the time played so that it goes on without a jump across the loops;
//   - a colour (the keys carry an RGB) or a point (two scalar tracks, the axes, at path/x and path/y).
// A track has a mode (Mode). Interpolated (the default): the value between its keys is written each frame, through the track's filters.
// Steps: the value of the last key reached is written each frame, until the next one (a number, a colour, an axis). Events: nothing is
// written between the keys; each key is applied once, as the playhead reaches it, with its typed arguments: it fires an action (a
// Trigger), or sets a switch, a choice or a number to the key's value.
//
// Filters are the interactions' (interaction::Stage): the value of a track goes through them before it reaches its destination.
#include <pxs/core/interaction/interaction.h>
#include <pxs/core/timeline/timeline.h>
#include <pxs/core/value.h>

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::core::animation {

// ---- limits of what is read (a file, a client): a document past one of them is refused as a whole

inline constexpr std::size_t kMaxTracks = 256;
inline constexpr std::size_t kMaxKeys = 4096;      // keys of a track
inline constexpr std::size_t kMaxArguments = 64;   // typed arguments of a key
inline constexpr std::size_t kMaxBlobBytes = 65536; // one blob argument, decoded
inline constexpr double kMaxDuration = 36000;      // seconds

// ---- the model

enum class Mode : std::uint8_t {
    Interpolated, // the value between the keys, by each key's curve
    Steps,        // the value of the last key reached, until the next one
    Events,       // each key applied once, as the playhead reaches it
};

struct Track {
    std::string name;  // display name, independent of the destination
    std::string slug;  // stable address segment
    std::uint64_t holder = 0; // the holder driven (a layer's id; 0: the application's own)
    std::string path;  // the number (an event track: the action or the switch) at that holder; empty: none, the value is only computed
    bool enabled = true;
    // What is written between the keys (see the top of this file). An oscillator writes its wave whatever its mode (the keys are kept)
    Mode mode = Mode::Interpolated;
    bool oscillating = false; // an oscillator instead of keys (the keys are kept, should it go back to them)
    timeline::Oscillator oscillator;
    bool unitCurve = false;   // the curve's scale starts as 0..1, independent of the output
    bool color = false;       // drives path/r, path/g, path/b together; alpha is left alone
    std::vector<timeline::Key> keys; // sorted by time
    std::vector<interaction::Stage> filters;
    std::vector<Track> axes;  // a point: two scalar tracks (x, y), at path/x and path/y; no nested points
    // Where it is (not saved): what was read when the animation started, for a first key that is "the current value"
    double captured = timeline::kNoValue;
    std::array<double, 3> capturedRgb = timeline::kNoColor;

    bool isPoint() const { return axes.size() == 2; }
    // The key a stepped track is at: the last one reached (the first, before it)
    std::size_t stepAt(double position) const
    {
        std::size_t k = 0;
        while (k + 1 < keys.size() && keys[k + 1].t <= position) ++k;
        return k;
    }
    bool steps() const { return mode == Mode::Steps && !keys.empty(); }
    // nan: no value (a curve without keys)
    double valueAt(double position, double played) const
    {
        if (oscillating) return oscillator.valueAt(played);
        return steps() ? timeline::keyValue(keys, stepAt(position), captured) : timeline::curveAt(keys, position, captured);
    }
    double keyValue(std::size_t k) const { return timeline::keyValue(keys, k, captured); }
    std::array<double, 3> keyColor(std::size_t k) const { return timeline::keyColor(keys, k, capturedRgb); }
    std::array<double, 3> colorAt(double position) const
    {
        return steps() ? timeline::keyColor(keys, stepAt(position), capturedRgb) : timeline::colorAt(keys, position, capturedRgb);
    }
    // Its keys are applied one by one, not written as a value (a point's own mode is its axes')
    bool isEvents() const { return mode == Mode::Events && !oscillating && !isPoint(); }
    // The addresses it writes: path; path/r, path/g, path/b; path/x, path/y (an axis that is on)
    std::vector<std::string> drivenPaths() const;
    bool drives(const std::string &p) const;
};

struct Animation : timeline::Transport {
    std::uint64_t id = 0; // stable (sequences refer to it)
    std::string name;
    std::vector<Track> tracks;
};

// The keys of a track in time order (a point's two axes too: they take the track's holder and their own /x and /y)
void sortKeys(Track &track);

// Tracks edited while they play keep what was read when the animation started (a first key that is "the current value"), as `playing` has
// it for the same target. An editor's copy may be older than that start, an undone edit older still
void keepCaptured(std::vector<Track> &edited, const std::vector<Track> &playing);

// The holders the tracks of these animations drive (0, the application's own, is none)
std::set<std::uint64_t> referencedHolders(const std::vector<Animation> &animations);

// ---- saved
//
// A track as JSON: its keys [t, v, curve, "current", {"in": [dt, dv], "out": [dt, dv], "args": [...]}] (all but t and v only when they
// matter), its oscillator, its filters, and its mode: "interpolate": false when it does not glide (then "hold": false when it fires its keys as events, not steps). A colour: "type": "color" and an [r, g, b] in place of v;
// a point: "type": "point2d" and its two axes. What a track drives (its holder and its path) is written beside them. The arguments of a
// key are typed pairs with OSC's tags: ["N"], ["T"], ["F"], ["i", n], ["h", "text"], ["f", x], ["d", x], ["s", text], ["b", base64].
//
// The definition (what a project keeps) and the snapshot (the definition and where the transport is: playing, paused or stopped, its
// clock). Read leniently (a value that is not of its type gives the default, every clamp kept) and bounded (kMax…): nothing for a text
// that is not one or goes past a limit.
std::string toJson(const Animation &animation);
// One track alone, as the definition writes it (what it drives, its holder and its path, included), and back (its keys kept within
// `duration`; nothing for a text that is not a track or goes past a limit)
std::string toJson(const Track &track);
std::optional<Track> trackFromJson(std::string_view json, double duration);
// The names the files give to a wave and to a loop mode ("sine"… "smooth_random"; "once", "loop", "pingpong")
const char *waveKey(timeline::Wave wave);
const char *loopKey(timeline::Loop loop);
std::optional<timeline::Loop> loopFromKey(std::string_view key);
std::optional<Animation> animationFromJson(std::string_view json);
std::string snapshotToJson(const Animation &animation);
std::optional<Animation> animationSnapshotFromJson(std::string_view json);

// ---- the player

// Where the values go. Each write returns false when nothing was written (a locked layer, no such number). The application's own
// rules (a locked layer, a fade running on a number, the sending of a device) are its sink's.
class Sink
{
public:
    virtual ~Sink();
    virtual bool setNumber(std::uint64_t holder, const std::string &path, double value) = 0;
    virtual bool setColor(std::uint64_t holder, const std::string &path, const std::array<double, 3> &rgb) = 0; // path/r, path/g, path/b
    // A NaN component: that axis is not driven (an axis that is off) and is left alone
    virtual bool setPoint(std::uint64_t holder, const std::string &path, double x, double y) = 0; // path/x, path/y
    // A key of a track that is not interpolated, as the playhead reaches it: sent once, never as a continuous value. Its `args` are
    // typed (a string, a blob, three floats, an integer…); without them, the key's number `v`
    virtual bool setEvent(std::uint64_t holder, const std::string &path, const timeline::Key &key) = 0;
    // The value of an address now: what a first key "current value" starts from
    virtual bool currentNumber(std::uint64_t holder, const std::string &path, double *value) const;
    virtual bool currentColor(std::uint64_t holder, const std::string &path, std::array<double, 3> *rgb) const;
    // A key was applied by an animation (the application's journal, its log)
    virtual void eventFired(std::uint64_t animation, std::uint64_t holder, const std::string &path);
};

// The playback of an animation: each step of its clock writes the values its tracks give where it is (numbers, colours, points, through
// their filters) and applies the keys its clock went through.
class Player
{
public:
    // One step of the clock by dt seconds: the values are written where it is now, the keys the clock crossed are applied, and when it is
    // over (Once, or its passes done) it is stopped at its start, its last values held. `values`, when given, gets each track's value
    // after its own filters (NaN for a track that gives none: not interpolated, a colour, a point, or disabled). False: it is over, or
    // was not playing
    bool advance(Animation &a, double dt, Sink &sink, std::vector<double> *values = nullptr);
    // The transport's action, with what it does around it: a Play applies the keys where it starts (the start, or where a Rewind or a
    // Seek put it since it last played), and so does a Rewind while it plays; the "current value" keys capture the values the animation
    // starts from, and the values are set at once (Play, Rewind, Seek)
    void control(Animation &a, timeline::Action action, double time, timeline::Loop loop, int repeat, Sink &sink,
                 std::vector<double> *values = nullptr); // `values` as in advance, for the values set at once
    // The values the "current value" keys start from are read now (the start of an animation)
    void capture(Animation &a, Sink &sink);
    // The values where the animation is now, without moving it
    void apply(const Animation &a, double dt, Sink &sink, std::vector<double> *values = nullptr);
    // The keys the clock goes through in (from, to], and those at `from` too when fromIncluded
    void fireKeys(const Animation &a, double from, double to, bool fromIncluded, Sink &sink);
    // The history of one filtered value: a track of an animation of a holder, and which of its components (a point has two, a colour
    // three, anything else one)
    struct Key {
        enum class Part : std::uint8_t { Value, X, Y, Red, Green, Blue };
        std::uint64_t holder = 0, animation = 0;
        std::uint32_t track = 0;
        Part part = Part::Value;
        friend auto operator<=>(const Key &, const Key &) = default;
    };
    // A track's filters through their own history, keyed by the holder, the animation and the track. Not a number: as is
    double filter(const Key &key, const std::vector<interaction::Stage> &filters, double raw, double dt, double played);
    static Key filterKey(std::uint64_t holder, std::uint64_t animation, std::size_t track, Key::Part part = Key::Part::Value);
    // Forgets the filters' history of a holder's own animation (animation 0), or of an animation (any holder); all of them
    void clearHistory(std::uint64_t holder, std::uint64_t animation);
    void clear() { m_filters.clear(); }
    // The signal of a filtered value as last computed: what came in, then the value after each filter. False: not computed yet
    bool signal(const Key &key, double *input, std::vector<double> *stages) const;

private:
    struct Runtime {
        std::vector<interaction::Stage> definition;
        std::vector<filter::StageView> views;
        filter::Chain chain;
        double played = -1;
    };
    std::map<Key, Runtime> m_filters;
};

} // namespace pxs::core::animation
