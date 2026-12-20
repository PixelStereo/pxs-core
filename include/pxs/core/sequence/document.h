#pragma once
// What a show keeps of its sequences: ordered steps (each recalls a snapshot or a preset, drives a timeline, starts another sequence or
// is a group of those), the timing profiles the steps share, and the document that writes them all. The model and its JSON; playing
// them is the application's (a step on its way, its waits and its follows are the engine's).
//
// A document is read leniently, like every format of the library: a member that is missing or not of its type gives its default, every
// number is clamped, a text that is not a document gives none. Only a limit (kMax… below) refuses a document.
#include <pxs/core/timeline/timeline.h>
#include <pxs/core/tree/preset.h>

#include <array>
#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::core::sequence {

inline constexpr std::size_t kMaxSequences = 1000;
inline constexpr std::size_t kMaxSteps = 20000;   // in a sequence
inline constexpr std::size_t kMaxGroup = 64;      // the steps of a group (one level only)
inline constexpr std::size_t kMaxRules = 4096;    // of one fade
inline constexpr std::size_t kMaxProfiles = 1000;
inline constexpr double kMaxSeconds = 3600;       // a wait, a fade, a rule's time or delay
inline constexpr double kMaxQuantize = 64;        // beats

// How a step times the snapshot or preset it recalls. The content keeps its own times; the step says how long the recall takes and how
// those times follow:
//  - Follow: the values with a time of their own keep it, the others take `seconds`;
//  - Scale: every stored time and delay stretched together, so that the longest stored one ends at `seconds`;
//  - Uniform: every value over `seconds`, without delay.
// A cut (a time of 0) stays a cut. `seconds` < 0: the content's own fade. `curve`: an easing of the application for every value (-1: each
// value's own). `rules`: what the step says of some values, over the mode; a rule is kept under a key the engine does not read (the
// application gives it one and resolves it). A value's own rule wins over its category's, which wins over the mode.
struct StepFade {
    enum class Mode { Follow = 0, Scale = 1, Uniform = 2 };
    // time and delay in seconds (< 0: as the step says), curve an easing of the application (-1: as the step says), anchor for a value that
    // does not fade, its moment: 0 start, 1 middle, 2 end of the step's fade (-1: none), plus `offset`
    struct Rule {
        double time = -1, delay = -1;
        int curve = -1;
        int anchor = -1;
        double offset = 0;
        bool isEmpty() const { return time < 0 && delay < 0 && curve < 0 && anchor < 0 && offset == 0; }
        bool operator==(const Rule &) const = default;
    };
    double seconds = -1;
    Mode mode = Mode::Follow;
    int curve = -1;
    std::map<std::string, Rule> rules;
    // Of the step, not of what the host plays: the timing profile it uses (0: none), and whether its mode is its own even when it is
    // Follow (a profile's Scale overridden by Follow). `resolved` takes both away
    std::uint64_t profile = 0;
    bool modeSet = false;
    bool isDefault() const { return seconds < 0 && mode == Mode::Follow && curve < 0 && rules.empty() && !profile && !modeSet; }
    bool operator==(const StepFade &) const = default;
};

// A way to time a recall, kept under a name and shared by the steps that use it. A step that uses one says only what it changes
struct TimingProfile {
    std::uint64_t id = 0;
    std::string name;
    StepFade fade;
    bool operator==(const TimingProfile &) const = default;
};

// A step's fade as it is played: its own seconds, mode, curve and rules, over its profile's (a rule field by field). Unknown profile: its own
StepFade resolved(const StepFade &own, const std::vector<TimingProfile> &profiles);

enum class Continue { Wait = 0, AutoFollow = 1 };

struct CueRelease {
    enum class Mode { Stop, Pause, Fade, Preset };
    Mode mode = Mode::Stop;
    double seconds = 1;
    std::uint64_t snapshot = 0;
    bool operator==(const CueRelease &) const = default;
    double remaining(double elapsed) const {
        return seconds > 0 ? std::clamp(1. - elapsed / seconds, 0., 1.) : 0.;
    }
};

// A release fades the frozen, post-modulation values. The host tracks ownership
// so another cue can take over any one of these destinations independently.
template<class Destination>
struct ReleaseFade {
    double start = 0;
    CueRelease release;
    std::map<Destination, double> values;
    double gain(double now) const { return release.remaining(now - start); }
    template<class Write>
    bool advance(double now, Write write) const {
        const double scale = gain(now);
        for (const auto &[target, initial] : values) write(target, initial * scale);
        return scale <= 0;
    }
};

struct CueControl {
    // Section, group and cue are conjunctive. Copies travel with a cue on moves and clipboard operations.
    std::array<std::uint64_t, 3> holds{};
    std::uint64_t weight = 0;
    double depth = 1;

    CueRelease release;
    enum class Condition { Unused, Missing, Expired, Low, Held };
    struct Assessment {
        std::array<Condition, 3> gates{};
        std::optional<double> multiplier;
        bool permitted = true;
    };
    template<class Read, class Fresh>
    Assessment assess(Read read, Fresh fresh) const {
        Assessment result;
        for (std::size_t i = 0; i < holds.size(); ++i) {
            if (!holds[i]) continue;
            const auto v = read(holds[i]);
            result.gates[i] = !v ? Condition::Missing : !fresh(holds[i]) ? Condition::Expired
                : *v >= .5 ? Condition::Held : Condition::Low;
            if (result.gates[i] != Condition::Held) result.permitted = false;
        }
        if (weight) {
            if (const auto v = read(weight)) result.multiplier = factor(*v);
            else result.permitted = false;
        }
        return result;
    }
    bool controlled() const { return weight || holds[0] || holds[1] || holds[2]; }
    double factor(double input) const { return 1 - depth * (1 - std::clamp(input, 0., 1.)); }
};

struct Step {
    std::uint64_t snapshot = 0; // its id (0: none yet)
    std::string description;    // advance notice for the operator
    std::uint64_t timeline = 0; // or a timeline's (an animation's) id, driven by `action`
    timeline::Action action = timeline::Action::Play;
    double seekTime = 0;                   // Seek
    timeline::Loop loop = timeline::Loop::Loop; // LoopMode
    int repeat = 0;                        // LoopMode
    double speed = 1;                      // Speed
    StepFade fade; // of a snapshot or a preset
    double preWait = 0, postWait = 0; // seconds (beats when its sequence counts in beats: Sequence::beats)
    // A step started by a GO waits for the next multiple of this many beats of the show's clock (1: the beat, 4: the bar), then its
    // pre-wait. 0: no grid. A stopped clock never gets there: no grid then
    double quantize = 0;
    Continue next = Continue::Wait;
    std::uint64_t preset = 0;
    tree::Preset presetOverrides;
    std::uint64_t sequence = 0; // starts this sequence from its first step
    std::vector<Step> actions;  // a flat group of steps, on this one's GO, each with its own waits inside it
    bool open = true;           // a group: its steps shown in the list (nothing else depends on it)
    // Consecutive steps with the same id are shown as a group played one GO at a time: steps like any other for all that plays them
    std::uint64_t folder = 0;
    double at = -1; // its timecode on the sequence's clock, in seconds (< 0: none)
    std::uint64_t runtimeId = 0; // stable across edits; given by the engine, not written
    std::string section{}, group{}, scene{};
    CueControl control{};
};

struct Sequence {
    std::uint64_t id = 0; // stable across edits, saves and loads (a step names a sequence by it)
    std::string name;
    bool loop = false; // GO on the last step goes to the first
    // Its steps' pre- and post-waits are in beats, at the tempo of the clock when the step is started
    bool beats = false;
    bool editMode = false; // suspend external timecode and automatic chaining while editing
    bool tracking = true;  // a jump plays first what the steps before it leave
    std::vector<std::uint64_t> closedFolders; // those groups of steps folded in the list
    std::vector<Step> steps;
    std::uint64_t clockLayer = 0; // the clock its steps' timecodes are on: a value of the show (a layer's id, 0: the composition)
    std::string clockParam;       // in seconds, as "playhead" or "tc/position" (empty: none)

    // Extend a range to the boundaries of its contiguous sections or groups.
    void assignHold(std::size_t first, std::size_t end, std::size_t level, std::uint64_t variable) {
        if (first >= end || end > steps.size() || level > 2) return;
        const auto together = [&](std::size_t left, std::size_t right) {
            return level < 2 && steps[left].section == steps[right].section
                && (!level || steps[left].group == steps[right].group);
        };
        while (first && together(first - 1, first)) --first;
        while (end < steps.size() && together(end - 1, end)) ++end;
        for (; first < end; ++first) steps[first].control.holds[level] = variable;
    }
};

// Everything a show keeps of its sequences, in one document: the profiles are read with the sequences, never before or after
struct Document {
    std::vector<Sequence> sequences;
    std::vector<TimingProfile> profiles;
};

// A step alone (the clipboard), and a document
std::string toJson(const Step &step);
std::optional<Step> stepFromJson(std::string_view json);
std::string toJson(const Document &document);
// Nothing for a text that is not a document or goes past a limit. The sequences come out with an id each, none given twice: one that had
// none, or an id already taken, gets one above every id the document names (a sequence it starts included)
std::optional<Document> documentFromJson(std::string_view json);

} // namespace pxs::core::sequence
