#pragma once
// A preset by address: the values of some parameters of a Tree, and some actions to do after them. What an application keeps as a
// snapshot, a cue or a scene is this, whatever its parameters are: the tree says which ones there are.
//
// A parameter is held by its value (the VALUE OSCQuery would say). An action is held as "do this when the preset is recalled",
// with its arguments if it has some (Rewind, Start, Go to a cue): an action has no state, so a preset that holds one is what makes
// it part of a snapshot. Which actions a preset holds is its own choice: recalling a preset does not do every action of the
// application, only the ones it was given.
//
// Recalling puts the values first, then does the actions in their order, as a person would: the media is set to play, then
// rewound. A locked parameter keeps its value; an address the tree no longer has is counted, not an error.
#include <pxs/core/tree/model.h>
#include <pxs/core/tree/parameter.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <utility>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace pxs::core::tree {

struct Preset {
    struct Action {
        std::string address;
        std::string args; // a JSON array as OSCQuery writes values: numbers, strings, booleans (nested for an array); "" or "[]": none
    };

    std::string name;
    std::string scope; // selected capture scope in the preset library
    std::map<std::string, std::string> values; // address -> its VALUE, a JSON array (one entry per argument)
    std::vector<Action> actions;               // done after the values, in this order
    // The animations of parameters: address -> the animation as JSON text (the tree does not read it: whoever keeps the animations does).
    // A parameter that is not here keeps the animation it has. `rewind`: the addresses whose animation starts again from its start when the
    // preset is recalled; the others go on from where they are
    std::map<std::string, std::string> animations;
    std::set<std::string> rewind;

    double fade = 0;
    std::map<std::string, double> times, delays;
    std::map<std::string, int> curves;
    double timeAt(const std::string &path, double fadeOverride = -1) const;
    double delayAt(const std::string &path) const;
    int curveAt(const std::string &path) const;
    std::string id;
    Preset resolved(const Preset &overrides, double fadeOverride = -1, int curveOverride = -1) const;
    double duration() const;
    // A single numeric OSC argument, or no value for an incompatible override.
    std::optional<double> scalar(const std::string &path) const;

    bool isEmpty() const { return values.empty() && actions.empty(); }
    void removeParameter(const std::string &path);
    // The preset as JSON text, and back (a text that is not a JSON object, or members of another type, give what could be read)
    std::string toJson() const;
    static Preset fromJson(const std::string &json);
};

// Who keeps the animations of the parameters of a tree (animation::Registry): what a preset captures of them and recalls. The tree only
// carries their JSON.
class AnimationStore {
public:
    virtual ~AnimationStore();
    // The animation of that address as JSON text; none: it is not animated
    virtual std::optional<std::string> animationJson(const std::string &address) const = 0;
    // Gives that address this animation (replacing the one it has), starting it again from its start when `rewind`; false: refused (not
    // an animation, past a limit)
    virtual bool setAnimationJson(const std::string &address, const std::string &json, bool rewind) = 0;
    // Restarts the animation of that address, if it has one (a preset that holds no animation for it, but asks for the rewind)
    virtual void rewindAnimation(const std::string &address) = 0;
};

// What a recall did
struct RecallResult {
    int applied = 0; // values written
    int actions = 0; // actions done
    int locked = 0;  // values and actions refused: the node is locked
    int missing = 0; // addresses the tree does not have (or that cannot be written)
    int animations = 0; // animations given to their parameters
};

bool isPresetParameter(const Node &node);
bool isInPresetScope(const std::string &address, const std::string &scope);
std::vector<std::string> presetParameters(const Tree &tree, const std::string &scope);
// Holds the presettable parameters at these addresses (all when omitted), and these actions; and, given the store of their animations, the
// animations of the parameters it holds.
Preset capture(const Tree &tree, const std::vector<std::string> &only = {}, const std::vector<Preset::Action> &actions = {},
               const AnimationStore *animations = nullptr);
// The values, then the animations (with their rewind), then the actions. A locked parameter keeps its value and its animation.
RecallResult recall(Tree &tree, const Preset &preset, AnimationStore *animations = nullptr);

// One numeric target, for hosts whose live values are outside a Tree.
// Sample the starting value on the first frame after the delay. Without
// feedback, send only the target at the end rather than assuming zero.
struct PresetRamp {
    double target = 0, delay = 0, duration = 0;
    int curve = 0;
    std::optional<double> origin;
    bool started = false;
    bool complete(double elapsed) const { return elapsed >= delay + duration; }
    std::optional<double> sample(double elapsed, std::optional<double> current);
};

// Playback for numeric devices outside a Tree. Key is the host's address type.
// Use one recall for all its targets. Times are absolute seconds on the show clock.
template<class Key>
class NumericPresetPlayback {
public:
    struct Recall {
        std::uint64_t id = 0;
        std::string name;
        double start = 0;
    };
    struct Progress {
        std::string name;
        double start = 0, end = 0, delay = 0;
        std::size_t count = 0;
    };
    Recall begin(std::string name, double now) { return {++m_serial, std::move(name), now}; }
    bool active() const { return !m_jobs.empty(); }
    void clear() { m_jobs.clear(); }
    void cancel(const Key &key) { m_jobs.erase(key); }
    template<class Predicate>
    void cancelIf(Predicate matches)
    {
        std::erase_if(m_jobs, [&](const auto &entry) { return matches(entry.first); });
    }

    // Only the addressed job is replaced. An interrupted fade supplies the new
    // starting value even if the device has not echoed its last output yet.
    template<class Read, class Write>
    bool schedule(const Recall &recall, const Key &key, PresetRamp ramp, Read read, Write write)
    {
        auto old = m_jobs.extract(key);
        if (ramp.delay + ramp.duration <= 0) return write(key, ramp.target, true);
        if (ramp.delay == 0) {
            auto current = read(key);
            if (old) {
                auto &job = old.mapped();
                if (auto v = job.ramp.sample(recall.start - job.recall.start, current)) current = v;
            }
            ramp.sample(0, current);
        }
        m_jobs.emplace(key, Job{recall, ramp});
        return true;
    }

    // Reads only sample state. Writes may synchronously trigger another recall
    // or a stop, so check ownership again before each callback.
    template<class Read, class Write>
    void advance(double now, bool finish, Read read, Write write)
    {
        struct Frame { Key key; std::uint64_t serial; double value; bool done; };
        std::vector<Frame> frames;
        frames.reserve(m_jobs.size());
        for (auto &[key, job] : m_jobs) {
            auto &ramp = job.ramp;
            const double age = finish ? ramp.delay + ramp.duration : now - job.recall.start;
            const auto current = !ramp.started && age >= ramp.delay && !ramp.complete(age) ? read(key) : std::nullopt;
            if (auto sample = ramp.sample(age, current))
                frames.push_back({key, job.recall.id, *sample, ramp.complete(age)});
        }
        for (const auto &frame : frames) {
            auto it = m_jobs.find(frame.key);
            if (it == m_jobs.end() || it->second.recall.id != frame.serial) continue;
            if (frame.done) m_jobs.erase(it);
            write(frame.key, frame.value, frame.done);
        }
    }

    std::map<std::uint64_t, Progress> progress() const
    {
        std::map<std::uint64_t, Progress> result;
        for (const auto &[key, job] : m_jobs) {
            auto &row = result[job.recall.id];
            if (!row.count) {
                row.name = job.recall.name;
                row.start = job.recall.start;
                row.delay = job.ramp.delay;
            }
            row.delay = std::min(row.delay, job.ramp.delay);
            row.end = std::max(row.end, job.ramp.delay + job.ramp.duration);
            ++row.count;
        }
        return result;
    }
private:
    struct Job { Recall recall; PresetRamp ramp; };
    std::uint64_t m_serial = 0;
    std::map<Key, Job> m_jobs;
};

// The owner advances this with its show clock. A newer recall replaces only overlapping addresses.
class PresetPlayback {
public:
    void start(Tree &tree, const Preset &preset, AnimationStore *animations = nullptr);
    // Recalls the preset at once (its own times and delays ignored). A fade or delay running on an address it replaces is cancelled; the
    // others (a locked parameter, an address the preset does not hold) go on
    RecallResult replace(Tree &tree, const Preset &preset, AnimationStore *animations = nullptr);
    // A fade or a delay is running on that address (an animation of it waits: the preset's value is the one being set)
    bool drives(const std::string &path) const { return m_jobs.count(path) > 0; }
    void advance(Tree &tree, double seconds);
    void finish(Tree &tree);
    bool active() const { return !m_jobs.empty(); }
    void clear() { m_jobs.clear(); }
    void cancel(const std::string &path) { m_jobs.erase(path); } // the address is taken over: its value stays where it is
private:
    struct Job {
        ValueList target, current;
        std::vector<double> from, to;
        bool started = false;
        double delay, time;
        int curve;
        double elapsed = 0;
    };
    std::map<std::string, Job> m_jobs;
};

} // namespace pxs::core::tree
