#pragma once
// Interactions: a value driven from outside (a key, a MIDI controller, an OSC message, the sound) or by another value of the
// application (Internal), through a chain of filters, to a target. The logic only, with no toolkit: the model, its JSON, the chain of
// one interaction and the pick-up of its target. Where the values are and how they are written is the application's (runner.h's Host);
// the editor is the application's too.
//
// An interaction takes its source's value, as the source gives it (a key 1 / 0, MIDI 0..1, OSC as sent, Internal in the value's own
// units), through its shared filters, then its own filters, one after the other in their order, each on or off (filter.h); then the
// master level scales the result, which the target receives as it is, in its own units: a number that value; a switch is on from 0.5;
// a choice takes the one of that index in its list; an action fires each time it goes up past 0.5.
//
// Pick-up (faders, knobs): once the target was moved by something else, the interaction leaves it alone until its own value meets the
// target's (it is not made to jump). Jump: it sets it at once.
//
// A whole colour (an OSC 'r', or 3 / 4 numbers; or an Internal source that is a colour, its address without /r /g /b) driving a
// colour: each channel goes through the same chain with a state of its own, the result kept within 0..1; a Toggle does not apply.
// An XY mapping keeps X in the interaction and Y in one scalar child (`xyInputs`), each axis with its own input, range, filters and
// pick-up.
//
// Action mode (instead of the chain, the Mapping mode): each value the source gives is tested against its conditions (all of them, or
// any). When the answer becomes true, the "if true" consequences are done; when it becomes false, the "if false" ones (the very first
// answer: only if true); with no condition, each value does the "if true" ones.
//
// The targets are addressed by a holder (an id: a layer, a device…; 0 is the application's own) and a path in it.

#include <pxs/core/filter/filter.h>
#include <pxs/core/interaction/onset.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::core::interaction {

// ---- limits of what is read (a file, a client): a document past one of them is refused as a whole

inline constexpr std::size_t kMaxDocumentBytes = 16u << 20; // a whole document's JSON
inline constexpr std::size_t kMaxInteractions = 4096;
inline constexpr std::size_t kMaxGroups = 4096;
inline constexpr std::size_t kMaxStages = 64;        // filters in a chain (shared, own)
inline constexpr std::size_t kMaxCurveKeys = 256;    // keys of a Curve filter
inline constexpr std::size_t kMaxConditions = 64;
inline constexpr std::size_t kMaxConsequences = 64;  // "if true", "if false"
inline constexpr std::size_t kMaxOscArguments = 64;
inline constexpr std::size_t kMaxText = 4096;        // bytes of a name, an address, a path
inline constexpr std::size_t kMaxGraphNodes = 4096;
inline constexpr std::size_t kMaxGraphEdges = 16384;
inline constexpr std::size_t kMaxDepth = 64;         // nesting of a document's JSON (an OSC message's arguments are JSON too)

// ---- the model

enum class Source { Keyboard = 0, Midi, Osc, Internal, Audio, Device };
inline constexpr int kSourceCount = 6;
enum class MidiKind { ControlChange = 0, Note, PitchBend, ProgramChange };
enum class Takeover { PickUp = 0, Jump };
enum class Mode { Mapping = 0, Action };
// A test of the source's value: Equal (within a millionth), Not Equal, Greater, Greater or Equal, Less, Less or Equal, In Range [a, b],
// Out of Range
enum class ConditionOp { Equal = 0, NotEqual, Greater, GreaterOrEqual, Less, LessOrEqual, InRange, OutOfRange };
inline constexpr int kConditionOpCount = 8;
enum class AudioFeature { Band = 0, Level, Onset, Hit };

const char *key(Source s);      // as saved: "keyboard", "midi", "osc", "internal", "audio"
const char *key(MidiKind k);    // "cc", "note", "pitch_bend", "program"
const char *key(ConditionOp o); // "eq", "ne", "gt", "ge", "lt", "le", "in", "out"

struct Condition {
    ConditionOp op = ConditionOp::GreaterOrEqual;
    double a = 0.5, b = 1; // b: the range's upper end
    bool test(double x) const;
    bool operator==(const Condition &o) const { return op == o.op && a == o.a && b == o.b; }
    bool operator!=(const Condition &o) const { return !(*this == o); }
};

// What an Action does: sets a value (an action fired, a switch, a choice's index, a number over `time` seconds, eased by `curve`), or
// sends an OSC message (`oscDestination` "host:port", its address and its arguments: a JSON array, "$value" standing for the source's
// value)
struct Consequence {
    std::uint64_t holder = 0;
    std::string path;
    double value = 1;
    double time = 0;
    int curve = 3; // ease in-out
    std::string oscDestination, oscAddress;
    std::string oscArguments; // a JSON array as text ("": none)
    bool sendsOsc() const { return !oscDestination.empty(); }
    bool operator==(const Consequence &o) const;
};

// One filter of a chain: pxs-core's filter, with a label and, for an Envelope, the ADSR control it follows
struct Stage : filter::Stage {
    std::string name;        // optional display label
    std::string adsrControl; // Envelope: the key of an ADSR control of the application ("": its own settings)
    static Stage made(filter::Kind kind); // with its defaults (a Curve: straight)
    static Stage remap(double inMin, double inMax, double outMin, double outMax);
    bool operator==(const Stage &o) const;
    bool operator!=(const Stage &o) const { return !(*this == o); }
};

// What came in from a source
struct Event {
    Source source = Source::Keyboard;
    std::string address; // Keyboard: the key ("Space", "Shift+A"); OSC: the address; Internal: the control's path
    std::string port;    // MIDI: the input it came from
    int channel = 0;     // MIDI: 1..16
    MidiKind message = MidiKind::ControlChange;
    int number = 0;      // MIDI: the controller, the note, the program
    int argument = 0;    // OSC: which argument of the message
    double value = 0;    // Keyboard: 1 pressed, 0 released; MIDI: 0..1; OSC: the value as sent
    // A whole OSC colour (its type 'r', or an RGB / RGBA tuple). 0: a scalar event, 3: RGB (the target's alpha kept), 4: RGBA
    std::array<double, 4> color{{0, 0, 0, 1}};
    int colorComponents = 0;
    std::uint64_t holder = 0; // Device: its id; address is the device parameter's path
};

// A folder of the list: it holds interactions and other groups (`parent`, 0: the top level). Changes nothing of how they run
struct Group {
    std::uint64_t id = 0;
    std::string name;
    std::uint64_t parent = 0;
    bool operator==(const Group &o) const { return id == o.id && name == o.name && parent == o.parent; }
};

// A filter on in that chain moves by itself between two values (Average, Damper, Delay…): it needs frames, not only values
bool movesOverTime(const std::vector<Stage> &filters);

struct Interaction {
    std::uint64_t id = 0;
    std::string name;       // its own (empty: described by its source and its target)
    std::uint64_t group = 0;
    bool enabled = true;
    Source source = Source::Keyboard;

    // The source
    std::string key;         // Keyboard
    std::string midiPort;    // MIDI: an input by name ("": any)
    int midiChannel = 0;     // MIDI: 1..16 (0: any)
    MidiKind midiMessage = MidiKind::ControlChange;
    int midiNumber = 0;
    std::string oscAddress;  // OSC
    int oscArgument = 0;
    std::uint64_t sourceHolder = 0; // Internal: a value of the application, its holder and its path
    std::string sourcePath;
    double audioLow = 20, audioHigh = 20000; // Audio: the band, Hz
    AudioFeature audioFeature = AudioFeature::Band;
    double audioSensitivity = 0.5; // Hit: how faint a hit it hears (0..1)
    double audioGap = 0.08;        // Hit: the shortest time between two hits (seconds)
    bool audioInput = false;       // the live input (true) or the program mix

    // The target
    std::uint64_t holder = 0;
    std::string path;
    bool colorMapAlpha = false; // a whole colour drives the alpha too
    std::vector<Interaction> xyInputs; // an XY mapping: its Y input (one, scalar, no target of its own)
    bool drives(const std::string &p) const;

    // Action mode
    Mode mode = Mode::Mapping;
    std::vector<Condition> conditions;
    bool conditionsAll = true;
    std::vector<Consequence> onTrue, onFalse;
    bool isAction() const { return mode == Mode::Action; }
    bool conditionsMet(double x) const; // none: true

    // The chain
    double master = 1; // 0..1
    std::vector<Stage> sharedFilters; // before the target branches
    std::vector<Stage> filters;       // its own, in their order
    Takeover takeover = Takeover::Jump;
    bool movesOverTime() const; // a filter of its own that needs time, or counts presses (Toggle): its values are not taken one by one

    bool matches(const Event &e) const; // the event is from its source (Internal and Audio are read, not sent)
    // A new one, set for its kind of source (MIDI and OSC: pick-up)
    static Interaction made(Source s);
};

// ---- who is referred to

// The holders (a device, a layer…) the interactions name: their target, their Internal source, the targets of their actions and of their XY
// inputs. 0, the application's own, is none. An interaction whose holder is gone is not removed with it: it stays, writes nothing (the host
// answers false) and writes again when the holder is back; this set is what keeps that holder known meanwhile
std::set<std::uint64_t> referencedHolders(const std::vector<Interaction> &interactions);

// ---- JSON: one format for every application

// An interaction as a JSON object; nothing for a text that is not one, or past a limit
std::string toJson(const Interaction &it);
std::optional<Interaction> interactionFromJson(std::string_view json);
std::string toJson(const Stage &s);
std::optional<Stage> stageFromJson(std::string_view json);

// ---- the chain of one interaction, from its source's values to its target's. Pure: no clock (the frames' durations are given)

class Processor
{
public:
    void input(double raw) { m_chain.input(raw); }              // a value from the source (in its units)
    void input(const Interaction &, double raw) { input(raw); } // as it was asked before: the settings are not used
    // One frame of dt seconds: the result after the filters and the master (none: nothing came in yet)
    std::optional<double> step(const Interaction &it, double dt) { return step(it.filters, it.master, dt); }
    std::optional<double> step(const std::vector<Stage> &filters, double master, double dt);
    // One channel of a whole colour: the shared filters then the interaction's own, but a Toggle (a channel is not pressed), and `master`
    // (the alpha is not under the master). Nothing is copied
    std::optional<double> stepChannel(const Interaction &it, double master, double dt);
    std::optional<double> level() const { return m_chain.level(); }           // the source's last value
    std::optional<double> output() const { return m_out; }                    // the last result of step
    std::optional<double> curveInput() const { return m_chain.curveInput(); } // what entered the first curve on
    const std::vector<double> &stageOutputs() const { return m_chain.stageOutputs(); }
    void reset() { *this = Processor(); }
    // A Hit source: the pulse of this interaction's own detector, from the flux of its audio input
    double hit(const OnsetFlux &flux, const Interaction &it, double dt)
    {
        return m_hit.step(flux, it.audioLow, it.audioHigh, it.audioSensitivity, it.audioGap, dt);
    }

private:
    OnsetDetector m_hit;
    filter::Chain m_chain;
    std::vector<filter::StageView> m_views;
    std::optional<double> m_out;
};

// The shared filters: a chain run once before the target branches
class SharedChain
{
public:
    std::optional<double> input(const std::vector<Stage> &filters, double value);
    std::optional<double> advance(const std::vector<Stage> &filters, double dt); // a result that changed, else none
    std::optional<double> sample(const std::vector<Stage> &filters, double value, double dt);
    void reset() { m_processor.reset(); m_last.reset(); }
    std::optional<double> output() const { return m_last; }
    std::optional<double> level() const { return m_processor.level(); }
    const std::vector<double> &stageOutputs() const { return m_processor.stageOutputs(); }

private:
    Processor m_processor;
    std::optional<double> m_last;
};

// Where a number target stands for an interaction: what it wrote last, and whether it holds it (pick-up)
struct TargetState {
    bool caught = false;
    std::optional<double> written, prevOut;
    bool above = false; // an action: the last output was above the middle
    // A result and the target's value now: the value to write, if any
    std::optional<double> numberToWrite(const Interaction &it, double out, double current, double tolerance);
};

// A colour target's pick-up: every channel has to meet the target's before the interaction takes it over
struct ColorTargetState {
    bool caught = false;
    std::array<bool, 4> met{{false, false, false, false}};
    std::optional<std::array<double, 4>> written, prevOut;
    // `v`: the interaction's colour (0..1 a channel); `current`: the target's now; `channels`: 3 or 4. The values to write, if any
    std::optional<std::array<double, 4>> toWrite(const Interaction &it, const std::array<double, 4> &v,
                                                 const std::array<double, 4> &current, int channels, double tolerance);
};

// The live numbers of an interaction, for what shows it
struct Telemetry {
    std::uint64_t id = 0;
    double input = 0, output = 0, curveInput = 0;
    double yInput = 0, yOutput = 0, yCurveInput = 0;
    bool hasY = false;
    int met = -1; // an Action: its conditions held (1) or not (0) at the last value; -1: none yet, or a Mapping
    std::vector<double> stages, yStages; // the value after each filter (X's, Y's)
};

} // namespace pxs::core::interaction
