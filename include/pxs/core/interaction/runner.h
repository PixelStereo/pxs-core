#pragma once
// The interactions run, one implementation for every application: the list of interactions
// (interaction.h) and the graph (graph.h), the events their sources give, and the chains stepped each frame, their results written to
// their targets.
//
// The application gives a Host: what is at an address of a holder (its declaration, its value now) and how a value is written there. A
// holder is a layer, a device…, by its id; 0 is the application's own. Everything else an application does around a write (a locked
// holder, a fade let go, its own outputs, OSC sent, audio measured, an ADSR control, its journal) is a hook of the Host, none of them
// needed.
//
// No clock and no thread of its own: time moves by the dt given to step() (the learning's settle time too). feed() and the learning are
// safe from any thread (the runner's own lock) and never call the Host. Everything else is called with the application's lock held (the
// one its values are under), on the thread that steps; the Host is only called from inside those calls, on that thread.
//
// What stays the application's, around the runner: its journal of the events, its own output buffers (cleared before step() when it
// rebuilds them each frame), what follows an edit of the list or the graph (the setters only change the runner: the application updates
// its MIDI inputs with wantsMidi() and tells its views).
#include <pxs/core/feed/deferred.h>
#include <pxs/core/interaction/graph.h>
#include <pxs/core/interaction/interaction.h>
#include <pxs/core/value.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <algorithm>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::core::interaction {

// What is at an address, as the runner needs it: its type (the order of tree::ParamInfo's, and of the C interface's), whether it can be
// read and written, its range and step, a choice's keys, the colour or point it is a component of
struct Info {
    enum class Type { Float = 0, Int, Bool, Choice, Text, Trigger };
    enum Access { Read = 1, Write = 2, ReadWrite = 3 };
    Type type = Type::Float;
    int access = ReadWrite;
    double min = 0, max = 1, step = 0.01;
    std::vector<std::string> choices;
    int colorComponent = -1; // explicit RGB(A) member at <colour path>/r,g,b,a
    int pointComponent = -1; // explicit XY member at <point path>/x,y
    bool isNumber() const { return type == Type::Float || type == Type::Int; }
    // A number held within the range (a range that is not one, max not above min, holds nothing)
    double within(double v) const { return max > min ? std::clamp(v, min, max) : v; }
    // The choice a number names, its place among the keys: the nearest one (there is at least one)
    std::size_t choiceAt(double v) const { return v > 0 ? std::size_t(std::lround(std::min(v, double(choices.size() - 1)))) : 0; }
};

class Host
{
public:
    virtual ~Host();

    // ---- needed

    // The declaration of what is at that address; false: nothing
    virtual bool info(std::uint64_t holder, const std::string &path, Info *out) const = 0;
    // Its value now as a number: a number, a switch 0 / 1, a choice's index (what an Internal source follows, what a pick-up compares)
    virtual bool read(std::uint64_t holder, const std::string &path, double *value) const = 0;
    // Writes a value there: a number (a double, within the range the target declared), a switch (a bool), a choice's key (a string); Nil
    // fires an action. False: not written (a point's X and Y are the exception: raw XY units, the host holds them)
    virtual bool write(std::uint64_t holder, const std::string &path, const Value &value) = 0;

    // ---- hooks (by default: nothing)

    virtual bool writable(std::uint64_t holder) const; // a holder that is not written now (a locked layer): false
    virtual void written(std::uint64_t holder, const std::string &path); // an interaction wrote there (a fade on it lets go)
    // An output of the application's own at that address of holder 0 (a device, OSC, DMX, MIDI…): true when it is one, written or not
    virtual bool writeOutput(const std::string &path, double value, bool action);
    virtual bool rewritesEachFrame(const std::string &path) const; // an output written each frame, even unchanged (a DMX channel)
    // What an Action does. By default: OSC sent by sendOsc, an output of the application's own (writeOutput: the consequence's value, the
    // source's for an "output/osc/…" one), else the value set at once (setEventValue). The default does not ramp: a number with a time is
    // set at once too; an application that ramps it overrides this
    virtual void runConsequence(const Consequence &c, double sourceValue);
    virtual void sendOsc(const Consequence &c, double sourceValue);
    // Audio: the program mix (input false) or the live input. A band's level (Hz), the overall level, the onset, the flux of the last hops
    virtual double audioBand(bool input, double lowHz, double highHz);
    virtual double audioLevel(bool input);
    virtual double audioOnset(bool input);
    virtual OnsetFlux audioFlux(bool input);
    // An ADSR control of the application (an Envelope filter follows its four numbers): false, none of that key
    virtual bool adsr(const std::string &key, std::array<double, 4> *attackDecaySustainRelease) const;
    virtual void fired(std::uint64_t interaction, bool met); // an Action's answer changed

    // The value set at once, as an event of a timeline does: an action fired, a switch, a choice's index, a number (what runConsequence
    // does by default)
    bool setEventValue(std::uint64_t holder, const std::string &path, double value);
};

class Runner
{
public:
    static constexpr std::size_t kMaxEvents = 8192; // a flood is cut, not kept forever

    explicit Runner(Host &host) : m_host(host) {}
    Runner(const Runner &) = delete;
    Runner &operator=(const Runner &) = delete;

    // ---- the list
    // What step() walks is not changed under it: the application is called from step() (a value written reaches its own code), and what it
    // asks of the runner from there (add, set, remove, load, reset…) is accepted and made when the step ends, in the order it was asked. The
    // answer is the one the call has now: an id for an add (known at once), whether the id exists for a set or a remove, whether a document
    // or a graph is valid for a load or a graph. The reading calls show the list as it is, so not yet the change. (`feed` and `setLearning`
    // are fine at any time, from any thread.)
    const std::vector<Interaction> &interactions() const { return m_interactions; }
    const std::vector<Group> &groups() const { return m_groups; }
    // The whole list (undo, a file); ids 0 are given one, names made unique; the state of those that stay is kept (a fader held is not
    // let go by an edit), unless what drives them changed. With the groups: those of an unknown parent, or that would hold
    // themselves, go to the top level
    void setInteractions(const std::vector<Interaction> &list);
    void setInteractions(const std::vector<Interaction> &list, const std::vector<Group> &groups);
    std::uint64_t addInteraction(const Interaction &it); // its id, 0 when refused (kMaxInteractions are there)
    bool setInteraction(const Interaction &it);          // by its id
    bool removeInteraction(std::uint64_t id);
    // Where a target is set: a point (path/x, path/y) gets its Y input, made from the X one
    void configureTarget(Interaction &it, std::uint64_t holder, const std::string &path) const;

    // ---- the graph
    const Graph &graph() const { return m_graph; }
    bool setGraph(const Graph &graph, std::string *error = nullptr);

    // ---- a document: the list, its groups and the graph as JSON ({"interactions": […], "interaction_groups": […],
    // "interaction_graph": {…}}, the keys of a project file). All or nothing: a document that is not one, past a limit, or whose graph
    // does not compile changes nothing
    std::string toJson() const;
    bool load(std::string_view json, std::string *error = nullptr);

    // ---- the sources' events (any thread)
    void feed(const Event &e);
    void setLearning(bool on, std::optional<Source> kind = std::nullopt);
    bool learning() const;
    // The distinct sources heard while learning (pressed keys only), once `settleSeconds` of steps have passed since the first one
    std::vector<Event> takeLearned(double settleSeconds = 0.3);
    std::uint64_t droppedEvents() const { return m_dropped.load(std::memory_order_relaxed); }

    // An Internal Action follows an application's control address ("control/…" of holder 0): each value, as an event (even the same)
    void feedControlAction(const std::string &path, double value);

    // Does a frame have something to do? False: until a value is fed or something is edited, every step would do nothing (no event waits, no
    // source is read each frame, no filter moves on its own). A host that steps only while something moves asks this after each step
    bool needsFrames() const;
    // Told when that may have become true: from the thread that fed or edited, after the runner's own lock was let go. Set before anything
    // is fed
    void onActivity(std::function<void()> woken) { m_woken = std::move(woken); }

    // ---- each frame: the chains step by dt seconds and their targets are written
    void step(double dt);
    void reset(); // every chain starts again
    void invalidateOutputs(std::string_view prefix);
    void remapControlEvents(const std::function<void(std::string &)> &remap);

    // ---- what is shown and asked
    bool levels(std::uint64_t id, double *level, double *output, double *curveIn) const;
    void sampleLevels(std::vector<Telemetry> *out) const; // sorted by id
    bool oscAddressClaimed(const std::string &address) const; // an enabled OSC source listens to it
    bool wantsMidi() const;                                   // an enabled MIDI source (or learning)
    std::optional<double> lastOutput(std::uint64_t id) const; // a Mapping's last result
    std::optional<double> sharedOutput(std::uint64_t id) const; // a Mapping's last result after its shared filters

private:
    struct Run {
        Processor proc;
        SharedChain shared;
        TargetState target;
        std::optional<double> lastOut;
        double lastInternal = std::numeric_limits<double>::quiet_NaN();
        std::array<double, 4> lastColor{{0, 0, 0, 1}}; // an Internal colour source: what it was last read as
        bool lastColorValid = false;
        std::string colorPathsFor; // the source address the four channel addresses below are made for
        std::array<std::string, 4> colorPaths;
        // The addresses under its target (a point's two axes, a colour's channels), made once for the target they were made for: a frame
        // allocates nothing for them
        std::string targetFor;
        std::array<std::string, 2> axisPaths;
        std::array<std::string, 4> channelTargets;
        std::optional<std::size_t> lastChoice; // for a target that cannot be read
        std::array<double, 4> color{{0, 0, 0, 1}};
        int colorComponents = 0; // last OSC message: RGB(A), or 0 for scalar
        std::array<Processor, 4> channels;               // a whole colour: each channel's chain
        std::array<std::optional<double>, 4> channelOut; // their last results
        ColorTargetState colorTarget;                    // its pick-up
        Processor xyY;
        TargetState xyYTarget;
        std::optional<double> xyYLastOut;
        double xyYLastInternal = std::numeric_limits<double>::quiet_NaN();
        std::optional<bool> actionMet; // an Action: whether its conditions held at the last value (none: no value yet)
    };
    struct Audio;
    struct Arrival { // what a Mapping's source gave in a frame
        bool fresh = false;  // a value came
        unsigned rises = 0;  // a Trigger target: the edges up to fire
    };

    static void pathsUnder(const Interaction &it, Run &run); // run.axisPaths and run.channelTargets, for it.path
    void followAdsrControls();
    void actionValues(const Interaction &it, Run &run, const std::vector<Event> &events, Audio &audio, double dt, std::vector<double> &values);
    void stepAction(const Interaction &it, Run &run, const std::vector<Event> &events, Audio &audio, double dt, std::vector<double> &values);
    void stepPoint(const Interaction &it, Run &run, const std::vector<Event> &events, Audio &audio, double dt);
    void stepMapping(const Interaction &it, Run &run, const std::vector<Event> &events, Audio &audio, double dt);
    Arrival readSource(const Interaction &it, Run &run, const std::vector<Event> &events, Audio &audio, double dt, const Info *target);
    void writeColor(const Interaction &it, Run &run, const std::optional<double> &out);
    void writeTarget(const Interaction &it, Run &run, const Info &target, double out, unsigned rises);
    void stepGraph(double dt, const std::vector<Event> &events, Audio &audio);
    void push(const Event &e);  // m_eventsMutex held
    void learn(const Event &e); // m_eventsMutex held
    // What the calls above make, now or when the step ends
    void assign(const std::vector<Interaction> &list);
    void assignGroups(const std::vector<Group> &groups);
    void replace(const Interaction &it);
    bool exists(std::uint64_t id) const;
    bool applyGraph(const Graph &graph, std::string *error);
    void forgetOutputs(std::string_view prefix);

    void wake() const
    {
        if (m_woken) m_woken();
    }

    Host &m_host;
    std::function<void()> m_woken;
    Deferred m_deferred; // inside step(): the changes asked are kept until it ends
    std::set<std::uint64_t> m_pending; // ids given to what waits to join the list
    std::vector<Interaction> m_interactions;
    std::vector<Group> m_groups;
    std::uint64_t m_nextId = 1, m_nextGroupId = 1;
    std::map<std::uint64_t, Run> m_run;

    Graph m_graph;
    GraphProcessor m_graphProcessor;
    std::map<std::uint64_t, TargetState> m_graphTargets;
    std::map<std::uint64_t, double> m_graphLastOutputs;

    mutable std::mutex m_eventsMutex;
    std::vector<Event> m_events; // since the last frame
    std::atomic<std::uint64_t> m_dropped{0};
    bool m_learn = false;
    std::optional<Source> m_learnKind;
    std::vector<Event> m_learned; // distinct sources, the first one first
    double m_learnElapsed = 0;    // seconds of steps since the first one was learned
};

} // namespace pxs::core::interaction
