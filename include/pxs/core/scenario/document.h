#pragma once
// A show as it is saved: its timelines, its cues, its rules, its variables, its presets and the inputs it recorded. Read whole, or not
// at all: a document whose references do not hold together is refused.
#include <pxs/core/animation/animation.h>
#include <pxs/core/scenario/scenario.h>
#include <pxs/core/sequence/document.h>
#include <pxs/core/tree/preset.h>

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pxs::core::scenario {

// The variables and the timelines as devices of an Address. The holder of a track is saved as a JSON number: exact up to 2^53
inline constexpr Id kVariableHolder = (Id(1) << 53) - 1;
inline constexpr Id kTimelineHolder = kVariableHolder - 1;

struct Document {
    static constexpr int kVersion = 2;
    static constexpr Time kMaxCooldown = 60000; // of a rule, in milliseconds

    struct Point {
        double x = 0, y = 0;
        bool operator==(const Point &) const = default;
    };
    struct NamedRule : Rule {
        std::string name, scene;       // scene: the only one it works in; empty: all
        std::optional<Point> position; // on the graph
    };
    struct Variable : Reading {
        Id id = 0;
        std::string name;
        Address source;
    };
    struct Preset {
        Id id = 0;
        std::string name;
        CaptureScope::Mode scope = CaptureScope::Mode::Empty;
        std::vector<CaptureScope::Entry> entries;
        tree::Preset timing; // its fades, its delays: the values are the entries
    };

    std::map<Id, animation::Animation> timelines;
    sequence::Document sequences;
    std::vector<NamedRule> rules;
    std::vector<Variable> variables;
    std::vector<Preset> presets;
    Id current = 0;                          // the timeline shown
    Id nextId = 1, nextPreset = 1;           // the ids never given: one of something removed is not given again
    std::map<Id, Point> positions;           // of the timelines, on the graph
    Session session;                         // the inputs recorded
    std::map<Id, double> sessionTimelines;   // what played when it was started, and where
    std::map<std::pair<Id, std::string>, double> sessionValues; // and the values
};

// What to look at before a show: it plays, but not as it may be meant to
struct Issue {
    enum class Kind {
        MissingVariable,      // `id`, held or weighted by a cue
        MissingReleasePreset,
        MissingTimeline,      // of a cue, or of a rule
        MissingPreset,
        SharedTarget,         // `text`: two timelines a cue plays write there
        NoAction,
        WeightWithoutPlay,    // a cue's weight applies to the timeline it plays
        UnusedScene,          // `text`: of a rule, no cue sets it
    };
    Kind kind = Kind::NoAction;
    std::string of;     // the name of the cue list, or of the rule
    std::size_t cue = 0; // from 1; 0: a rule
    Id id = 0;
    std::string text;
    bool operator==(const Issue &) const = default;
};
std::vector<Issue> review(const Document &document);

std::string toJson(const Document &document);
std::optional<Document> documentFromJson(std::string_view json);

} // namespace pxs::core::scenario
