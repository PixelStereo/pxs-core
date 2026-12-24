#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace pxs::core::scenario {

using Id = std::uint64_t;
using Time = std::int64_t; // milliseconds on a monotonic clock

struct Address {
    Id device = 0;
    std::string path;
    bool operator==(const Address &) const = default;
};

// Selection survives search filters and device changes. A full capture resolves
// its targets at capture time. A custom selection is keyed by device and path.
class CaptureScope {
public:
    enum class Mode { Empty, Full, Custom };
    struct Entry { Address target; double value = 0; };
    struct Result { std::vector<Entry> entries; std::vector<Address> missing; };
    Mode mode = Mode::Custom;
    void select(const Address &address, bool included);
    bool contains(const Address &address) const;
    void clear() { m_selected.clear(); }
    std::size_t size() const { return m_selected.size(); }
    Result capture(std::span<const Address> available,
                   const std::function<std::optional<double>(const Address &)> &read) const;
private:
    std::set<std::pair<Id, std::string>> m_selected;
};

enum class Mode { Parallel, Replace, After };
// Queue retains one pending launch per rule. The latest accepted cause wins.
enum class Retrigger { Ignore, Restart, Queue };
enum class Edge { Rising, Falling };
enum class State { Missing, Stopped, Paused, Playing };

struct Rule {
    Address source, target;
    Id timeline = 0, other = 0, onlyWhile = 0, completed = 0;
    double threshold = 0.65;
    Time cooldown = 300;
    Mode mode = Mode::Parallel;
    Retrigger retrigger = Retrigger::Ignore;
    Edge edge = Edge::Rising;
    bool operator==(const Rule &) const = default;
};

// Whether the rules lead back to where they start: relays from address to address, or timelines launched by each other's end. Only
// automatic links count: a gate or a cooldown does not guarantee that it ends
bool hasFeedback(std::span<const Rule> rules);

// How a variable reads its source: an input range mapped onto an output range, and a response time
struct Reading {
    static constexpr int kMaxSmoothing = 60000;
    bool mapping = false, clamp = true;
    double inputLow = 0, inputHigh = 1, outputLow = 0, outputHigh = 1;
    int smoothing = 0; // response time in milliseconds; 0: at once
    bool operator==(const Reading &) const = default;
    bool valid() const { return (!mapping || inputLow != inputHigh) && smoothing >= 0 && smoothing <= kMaxSmoothing; }
    // The same value from the same input, whatever the time it takes
    bool sameMapping(const Reading &other) const;
    // What an input reads as; none: not a number
    std::optional<double> read(double value) const;
    // Where `last` is on its way to `goal`, `seconds` later. Exactly the goal once it is there
    double approach(double last, double goal, double seconds) const;
};

struct Decision {
    enum class Kind { Crossed, Relay, Start, Stop, Missing, Blocked, Cooldown, Busy, Waiting };

    Decision(Kind k, std::size_t r, Id t = 0, double v = 0, Id c = 0)
        : kind(k), rule(r), timeline(t), value(v), cause(c) {}

    Kind kind;
    std::size_t rule;
    Id timeline;
    double value;
    Id cause;
};

class Graph {
public:
    using Status = std::function<State(Id)>;
    using Dispatch = std::function<void(const Decision &)>;

    // Callbacks may replace rules or reset the graph. That ends the current pass.
    // Identical rules retain their runtime, wherever they are now. Use reset() for a new session.
    bool waiting(std::size_t index) const { return index < m_runtime.size() && m_runtime[index].waiting; }
    std::function<bool(std::size_t)> enabled;
    void setRules(std::vector<Rule> rules);
    void reset();
    void cancelWaiting();
    void seed(const Address &source, double value);
    void input(const Address &source, double value, Time now, Id cause, const Status &status, const Dispatch &dispatch);
    void completed(Id timeline, Time now, Id cause, const Status &status, const Dispatch &dispatch);
    void advance(const Status &status, const Dispatch &dispatch);

private:
    struct Runtime {
        bool high = false, waiting = false;
        Time last = -1;
        Id cause = 0;
    };

    bool accept(std::size_t index, Time now, Id cause, const Status &status, const Dispatch &dispatch);
    void launch(std::size_t index, Id cause, const Status &status, const Dispatch &dispatch);
    Id m_revision = 0;
    std::vector<Rule> m_rules;
    std::vector<Runtime> m_runtime;
};

struct Sample {
    Time offset = 0;
    Address source;
    double value = 0;
};

// Capture order is retained for simultaneous samples. The caller supplies the clock.
class Session {
public:
    static constexpr std::size_t capacity = 200000;
    bool append(Sample sample);
    void clear();
    void rewind() { m_cursor = 0; }
    // Borrowed view, valid until the next append, clear or destruction.
    std::span<const Sample> due(Time offset);
    bool finished() const { return m_cursor == m_samples.size(); }
    const std::vector<Sample> &samples() const { return m_samples; }

private:
    std::vector<Sample> m_samples;
    std::size_t m_cursor = 0;
};

} // namespace pxs::core::scenario
