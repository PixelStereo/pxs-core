#pragma once
// Sequences played: ordered steps, each recalling a snapshot or a preset or driving a timeline, played by GO / GO BACK (the cue list of a
// show). Several sequences may run at once; the selected one is what GO and STOP edit, not what keeps running.
//
// A step waits its pre-wait after its GO, then recalls its snapshot, whose fade is the step's action (its duration: the snapshot's longest
// time), or acts on its timeline (Play: the time it plays, when it ends, followed as it goes: a speed or a loop mode changed meanwhile is
// taken into account, and a frozen timeline, speed 0, is waited for until it moves on and ends; the other actions take no time). What comes
// next (as in QLab):
//  - Wait: nothing, the next step waits for GO (a button, a key, OSC);
//  - AutoFollow: the next step gets its GO once the action is over, after the post-wait.
// A group holds steps that overlap: they share one GO and the group's own waits, and each has its pre-wait and post-wait within the group. The
// group's action is over with the last of them, post-wait included.
// Tracking (a sequence's mode, on by default): a jump to a step that is not the next one (a step played from the list, OSC, GO BACK, a timecode
// chasing) first plays at once what the steps before it would have left (from the last snapshot before it, each preset at its end and each
// timeline told what to do, in order, as if each had had its GO one after the other), then plays the step as usual. A step that starts another
// sequence is not played again then. A snapshot recalled does not stop the ones still running: only the values it holds itself are taken over.
//
// One thread: the one that calls it, which owns what the Host drives. Time moves only when `advance(seconds)` is called (by a timer, a frame, a
// test): the waits are exact to the time given, nothing sleeps, and a late call catches up at once. A GO plays its first step now.
#include <pxs/core/sequence/beat_clock.h>
#include <pxs/core/sequence/document.h>
#include <pxs/core/sequence/timing_histogram.h>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::core::sequence {

// What the sequencer asks of the application that holds the show: the snapshots and presets a step recalls, the timelines it drives, the
// musical clock. A host without snapshots or presets leaves those answers as they are: no snapshot, no duration, nothing recalled. The calls
// all come from the thread that calls the sequencer, and may call back into it (a recall that stops a sequence): what the sequencer was doing is
// looked at again afterwards.
class Host
{
public:
    virtual ~Host() = default;
    // Pure query, also checked at dispatch after a pre-wait.
    virtual bool permits(const CueControl &control) const { return !control.controlled(); }
    virtual void cueTimeline(const Step &st) {
        controlTimeline(st.timeline, st.action, st.action == timeline::Action::Speed ? st.speed : st.seekTime, st.loop, st.repeat);
    }

    // Snapshots: whether an id is one, its recall (false: not found), and how long the recall takes
    virtual bool hasSnapshot(std::uint64_t) const { return false; }
    virtual bool recallSnapshot(std::uint64_t, const StepFade &) { return false; }
    virtual double snapshotDuration(std::uint64_t, const StepFade &) const { return 0; }
    // Presets, the same, with the values the step overrides
    virtual bool hasPreset(std::uint64_t) const { return false; }
    virtual bool recallPreset(std::uint64_t, const StepFade &, const tree::Preset &) { return false; }
    virtual double presetDuration(std::uint64_t, const StepFade &, const tree::Preset &) const { return 0; }
    // Every recall on its way at its end now (fades, delayed values), not the timelines
    virtual void finishRecalls() {}

    // Timelines: what a step does to one (`value`: the seek time, or the speed), how long Play plays it (infinity: frozen), and how much is left
    // of what it plays now (0: it is not playing)
    virtual void controlTimeline(std::uint64_t id, timeline::Action action, double value, timeline::Loop loop, int repeat) = 0;
    virtual double timelinePlayTime(std::uint64_t id) const = 0;
    virtual double timelineRemaining(std::uint64_t id) const = 0;

    // The show's musical clock: steps counted in beats and quantized
    virtual const BeatClock &beatClock() const = 0;

    // A GO releases an emergency stop (Escape); a cue fired is an input that changes what is shown (the application's timings)
    virtual void resumeAfterStop() {}
    virtual void cueFired() {}
};

class Sequencer
{
public:
    // A step on its way: since its GO, through its pre-wait, its action, and until the next step's GO
    struct Run {
        int step = -1;
        std::uint64_t sequenceId = 0; // the identity of its sequence, whatever its place in the list
        Step target;                  // what it does (its snapshot, or its timeline and action)
        std::uint64_t snapshot = 0;
        double elapsed = 0; // since its GO
        double preWait = 0, duration = 0, postWait = 0;
        Continue next = Continue::Wait;
        double fixedDuration = 0; // non-timeline actions in a group, measured from its actual dispatch
        double trackedPost = 0;   // the post-wait of a group's timeline played, after the timeline ends
        double trackedEnd = 0;    // when the timelines played end, from the end of its pre-wait, as last seen
        // A group's actions still in their pre-wait, and when (its elapsed) they go: the next first
        std::vector<std::pair<double, Step>> pending;
        bool fired = false, continued = false;
        bool trackPending = false, tracking = false; // a Play: its action lasts as long as the timeline does
        std::vector<std::uint64_t> callers; // the sequences that started this one, to refuse a cycle
        std::uint64_t epoch = 0;            // a STOP makes it void
        // When the next step gets its GO, counted from this one's GO (< 0: never, Wait)
        double continueAt() const { return next == Continue::AutoFollow ? preWait + duration + postWait : -1; }
        double end() const;
    };
    // How late the steps fired (the time the caller let go by after the end of their pre-wait or of the step before), and how long their
    // recalls took (the host's time), in milliseconds
    struct Timing {
        TimingHistogram late, recall;
    };

    explicit Sequencer(Host &host);
    Sequencer(const Sequencer &) = delete;
    Sequencer &operator=(const Sequencer &) = delete;

    // ---- what the show keeps: the sequences and the timing profiles
    // Changes only on wholesale replacement, including clear and import.
    std::uint64_t documentRevision() const { return m_documentRevision; }
    const Document &document() const { return m_document; }
    // Replaces everything (the profiles too), stopping what is on its way; the playheads start again. `current`: the sequence selected
    void setDocument(Document document, int current = 0);
    std::string toJson() const;
    // false (nothing changed) for a text that is not a document
    bool fromJson(std::string_view json, int current = 0);
    void clear();

    int count() const { return int(m_document.sequences.size()); }
    const Sequence &sequence(int i) const;
    std::uint64_t sequenceId(int index) const;
    int indexOfSequence(std::uint64_t id) const; // -1: none
    // Keeps its id; the steps it still has keep their playhead and what is on their way. The step played is gone: the playhead is on the one
    // before it, so that GO plays the one that followed it
    void setSequence(int i, Sequence s);
    int add(Sequence s, int at = -1);    // a new id; the index it has
    void remove(int i);
    int current() const { return m_current; } // -1: none
    void setCurrent(int i);                   // select only: the others' waits and follows go on

    const std::vector<TimingProfile> &profiles() const { return m_document.profiles; }
    void setProfiles(std::vector<TimingProfile> profiles);
    std::uint64_t addProfile(const std::string &name, const StepFade &fade); // its id
    StepFade resolvedFade(const Step &step) const { return resolvedFade(step.fade); }
    StepFade resolvedFade(const StepFade &own) const { return resolved(own, m_document.profiles); }

    // ---- the playheads
    // The project's startup: a sequence and the step it plays when the project opens (-1: none)
    int startupSequence() const { return m_startupSequence; }
    void setStartupSequence(int i);
    int startupStep() const { return m_startupStep; }
    void setStartupStep(int step);
    bool startupGo() const { return m_startupGo; }
    void setStartupGo(bool go);
    void playStartup(); // the startup sequence selected, its step played (or only made the one GO plays)
    int position() const;          // the step last played in the selected sequence (-1: none yet)
    void setPosition(int step);    // without recalling
    int next() const;              // the step GO plays (-1: none, the end without a loop)
    int previous() const;          // the step GO BACK plays (-1: none)
    int positionOf(int index) const;
    // Seconds (of the time given to advance) since the step of sequence `index` received its GO
    double stepElapsed(int index) const;

    // ---- playing
    // GO / a given step: its pre-wait, then its snapshot, then what follows (chain = false: at once, and nothing follows). GO BACK: the
    // previous step at once, the waits still running are stopped
    bool go();
    bool back();
    // The next / the previous step at once, straight to its state: no pre-wait, nothing following it, its fade over as it is recalled
    bool goWithoutTiming();
    bool backWithoutTiming();
    bool goTo(int step, bool chain = true);
    void stop();    // cancel the waits and follows of the selected sequence
    void stopAll(); // of every sequence, the ones in the background too (the operator's panic button)
    // A given sequence by index or by id, whatever is selected (OSC /sequence/<n>/go, back, step, stop)
    bool goSequence(int index);
    bool backSequence(int index);
    bool goToStepOf(int index, int step);
    void stopSequence(int index);
    bool goById(std::uint64_t id);
    bool backById(std::uint64_t id);
    bool selectById(std::uint64_t id);
    bool stopById(std::uint64_t id);
    bool cueById(std::uint64_t sequence, std::uint64_t cue); // a step by its runtime id
    // A step made the one GO plays next: the step played and the show are left as they are. Its GO is then a jump (with tracking, the steps
    // before it are played at once first); any GO or jump drops it
    bool loadAsNext(int index, int step);
    // A snapshot recalled now, through the host, with a step's timing
    bool requestSnapshot(std::uint64_t id, const StepFade &fade = StepFade());

    // Moves every wait on by `seconds` of show time (a late call catches up: the time beyond a deadline is carried to what follows it, so chained
    // waits do not drift). Steps without any wait follow each other in the same call.
    void advance(double seconds);
    // Show seconds until the next known transition across all sequences.
    // Negative when idle, zero for an external timeline that needs polling.
    double nextWake() const;
    // A real-time host settles elapsed time before a new GO joins existing waits.
    std::function<void()> beforeGo;

    // A scene is armed after dispatch, until STOP, loss of a hold or a new GO.
    bool sceneActive(int index) const;
    void revokeScenes();
    bool running() const;               // waits or follows pending in the selected sequence (Stop is enabled)
    bool active(int sequenceIndex) const; // any step on its way
    bool anyActive() const { return !m_runs.empty(); }
    std::vector<Run> runs() const;      // the steps of the selected sequence on their way
    // A step's action: its snapshot's, or the time its timeline will play (Play on a timeline that ends; else 0; infinity: frozen)
    double stepDuration(const Step &step, double unit = 1) const; // unit: the seconds of a group's waits (of a beat, in beats)

    const Timing &timing() const { return m_timing; }
    void resetTiming() { m_timing = Timing(); }

    // Told when the definitions change (steps, sequences, profiles, the startup) and when a playhead or the selection moves. Not from inside an
    // edit: the caller has finished it
    std::function<void()> onChanged, onPositionChanged;
    // Told when a GO leaves something on its way (a wait, a follow, a timeline played): the caller that moves time with advance() starts its
    // clock, and stops it once anyActive() is false again
    std::function<void()> onActive;

private:
    void syncClock() { if (!m_advancing && beforeGo) beforeGo(); }
    bool valid(const Run &r) const;
    std::uint64_t epochOf(std::uint64_t owner) const;
    int nextOfIndex(int index) const;
    int previousOfIndex(int index) const;
    int loadedNextOf(int index) const;
    bool relativeGo(std::uint64_t owner, bool back);
    bool goToSequence(std::uint64_t owner, int step, bool chain, std::uint64_t cue = 0);
    bool goCut(int step);
    void stopOwner(std::uint64_t owner);
    void playAtOnce(const std::vector<Step> &steps);
    void applyStep(const Step &step);
    Run runOf(const Step &step, int index, bool chain, std::uint64_t owner, const Sequence &sequence) const;
    void normaliseIds(Sequence &s, bool freshIds);
    void changed() const;
    void positionChanged() const;

    Host &m_host;
    Document m_document;
    std::uint64_t m_documentRevision = 0;
    int m_current = -1;
    std::map<std::uint64_t, std::uint64_t> m_scenes;
    std::vector<int> m_positions; // the playhead of each sequence (not saved)
    std::map<std::uint64_t, std::uint64_t> m_loadedNext; // sequence id -> the step GO plays next (Load as Next), by its runtime id
    std::map<std::uint64_t, double> m_stepElapsed;        // sequence id -> seconds since its step's GO
    std::map<std::uint64_t, std::uint64_t> m_epochs;      // sequence id -> how many times it was stopped
    std::uint64_t m_globalEpoch = 0;                      // how many times everything was stopped
    std::uint64_t m_nextSequenceId = 1;
    std::uint64_t m_nextStepId = 1;
    std::uint64_t m_nextProfileId = 1;
    int m_startupSequence = -1;
    int m_startupStep = 0;
    bool m_startupGo = true;
    std::vector<Run> m_runs; // every sequence's steps on their way
    Timing m_timing;
    bool m_advancing = false; // inside advance(): a GO made by the host leaves its first round to the loop
    bool m_again = false;
};

} // namespace pxs::core::sequence
