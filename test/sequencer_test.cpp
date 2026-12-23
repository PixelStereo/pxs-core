// The sequencer playing, with a host of the test's own and time moved by hand: GO and its waits, follows, groups, BACK, STOP, loops, tracking,
// sequences that start sequences, the playheads through edits, the startup, a host that calls back into it.
#include <pxs/core/sequence/sequencer.h>

#include "check.h"

#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace pxs::core;
using namespace pxs::core::sequence;
using timeline::Action;

namespace {

// Snapshots 10, 11 and 12, preset 20, timelines 5 and 6 (each plays 2 s)
class TestHost : public Host
{
public:
    std::vector<std::uint64_t> recalled, presets;
    std::vector<StepFade> fades;
    std::vector<std::pair<std::uint64_t, Action>> controlled;
    std::map<std::uint64_t, double> remaining;
    std::map<std::uint64_t, double> playTime{{5, 2}, {6, 2}};
    double snapshotSeconds = 0;
    int finished = 0, released = 0, cues = 0;
    BeatClock clock;
    std::function<void(std::uint64_t)> onRecall; // a host that calls back into the sequencer

    bool hasSnapshot(std::uint64_t id) const override { return id == 10 || id == 11 || id == 12; }
    bool recallSnapshot(std::uint64_t id, const StepFade &fade) override
    {
        if (!hasSnapshot(id)) return false;
        recalled.push_back(id);
        fades.push_back(fade);
        if (onRecall) onRecall(id);
        return true;
    }
    double snapshotDuration(std::uint64_t id, const StepFade &fade) const override
    {
        if (!hasSnapshot(id)) return 0;
        return fade.mode == StepFade::Mode::Scale ? 3 : snapshotSeconds;
    }
    bool hasPreset(std::uint64_t id) const override { return id == 20; }
    bool recallPreset(std::uint64_t id, const StepFade &, const tree::Preset &) override
    {
        if (id != 20) return false;
        presets.push_back(id);
        return true;
    }
    void finishRecalls() override { ++finished; }
    void controlTimeline(std::uint64_t id, Action action, double, timeline::Loop, int) override
    {
        controlled.emplace_back(id, action);
        if (action == Action::Play) remaining[id] = playTime.count(id) ? playTime[id] : 0;
        if (action == Action::Stop) remaining[id] = 0;
    }
    double timelinePlayTime(std::uint64_t id) const override { return playTime.count(id) ? playTime.at(id) : 0; }
    double timelineRemaining(std::uint64_t id) const override
    {
        const auto it = remaining.find(id);
        return it == remaining.end() ? 0 : it->second;
    }
    const BeatClock &beatClock() const override { return clock; }
    void resumeAfterStop() override { ++released; }
    void cueFired() override { ++cues; }

    void pass(Sequencer &seq, double seconds) // the timelines and the waits move on together
    {
        for (auto &[id, left] : remaining) left = std::max(0.0, left - seconds);
        seq.advance(seconds);
    }
};

Step snapshotStep(std::uint64_t id, double preWait = 0, double postWait = 0, bool follow = false)
{
    Step st;
    st.snapshot = id;
    st.preWait = preWait;
    st.postWait = postWait;
    st.next = follow ? Continue::AutoFollow : Continue::Wait;
    return st;
}

Step timelineStep(std::uint64_t id, Action action, double preWait = 0)
{
    Step st;
    st.timeline = id;
    st.action = action;
    st.preWait = preWait;
    return st;
}

Step sequenceStep(std::uint64_t id)
{
    Step st;
    st.sequence = id;
    return st;
}

bool playedAt(const TestHost &h, std::uint64_t timeline, size_t at)
{
    return h.controlled.size() > at && h.controlled[at].first == timeline && h.controlled[at].second == Action::Play;
}

using Ids = std::vector<std::uint64_t>;

void go()
{
    TestHost host;
    Sequencer seq(host);
    Sequence s;
    s.name = "Show";
    s.steps = {snapshotStep(10, 0, 0.5, true), timelineStep(5, Action::Play), snapshotStep(11, 1)};
    seq.add(s);
    CHECK_EQ(seq.next(), 0);
    CHECK(seq.go());
    CHECK(host.recalled == Ids{10}); // at once
    CHECK_EQ(host.released, 1);
    CHECK_EQ(host.cues, 1);
    host.pass(seq, 0.4);
    CHECK(host.controlled.empty()); // the follow waits its post-wait
    host.pass(seq, 0.2);
    CHECK(playedAt(host, 5, 0)); // then the next step gets its GO
    CHECK(seq.position() == 1 && seq.next() == 2);
    CHECK(seq.go());
    host.pass(seq, 0.5);
    CHECK_EQ(host.recalled.size(), 1u); // its pre-wait is not over
    seq.stop();
    host.pass(seq, 1);
    CHECK_EQ(host.recalled.size(), 1u); // stopped: its pre-wait goes nowhere
    CHECK(seq.back());
    CHECK_EQ(seq.position(), 1);
    CHECK(!seq.running());
}

void waits()
{
    TestHost host;
    Sequencer seq(host);
    Sequence s;
    s.steps = {snapshotStep(10, 1), snapshotStep(11)};
    seq.add(s);
    seq.go();
    CHECK(host.recalled.empty() && seq.running() && seq.active(0) && seq.anyActive());
    host.pass(seq, 0.99);
    CHECK(host.recalled.empty());
    host.pass(seq, 0.02);
    CHECK(host.recalled == Ids{10});
    CHECK(!seq.running() && !seq.anyActive()); // a snapshot of no duration: over
    // A call that comes late catches up at once, and says how late
    seq.go();
    host.pass(seq, 0.5);
    CHECK(host.recalled.size() == 2 && host.recalled[1] == 11);
    CHECK_EQ(seq.timing().late.count, 2u); // two steps fired
    CHECK(seq.timing().late.max >= 0.0);
    seq.resetTiming();
    CHECK_EQ(seq.timing().late.count, 0u);
    // Time that is not a time moves nothing
    seq.setPosition(-1);
    seq.go();
    seq.advance(std::numeric_limits<double>::quiet_NaN());
    seq.advance(-5);
    CHECK(host.recalled.size() == 2 && seq.running()); // not a time: nothing moved, the pre-wait is still on
    host.pass(seq, 1.5);
    CHECK(host.recalled.size() == 3 && host.recalled[2] == 10);
}

void chain()
{
    // Follows chained: the time beyond a deadline is carried on, so that a late call does not make them drift
    TestHost host;
    Sequencer seq(host);
    Sequence s;
    s.steps = {snapshotStep(10, 0, 1, true), snapshotStep(11, 0, 1, true), snapshotStep(12)};
    seq.add(s);
    seq.go();
    CHECK(host.recalled == Ids{10});
    host.pass(seq, 2.5); // one late call: the second step's deadline (1 s) and the third's (2 s) are both behind
    CHECK(host.recalled == Ids({10, 11, 12}));
    CHECK(!seq.anyActive());
    CHECK_EQ(seq.position(), 2);
    // With a snapshot of a duration, the next step waits for it
    TestHost slow;
    slow.snapshotSeconds = 2;
    Sequencer seq2(slow);
    Sequence t;
    t.steps = {snapshotStep(10, 0, 0, true), snapshotStep(11)};
    seq2.add(t);
    seq2.go();
    slow.pass(seq2, 1.9);
    CHECK_EQ(slow.recalled.size(), 1u);
    slow.pass(seq2, 0.2);
    CHECK_EQ(slow.recalled.size(), 2u);
}

void loops()
{
    TestHost host;
    Sequencer seq(host);
    Sequence s;
    s.steps = {snapshotStep(10), snapshotStep(11)};
    seq.add(s);
    CHECK(seq.go() && seq.go());
    CHECK_EQ(seq.next(), -1);
    CHECK(!seq.go()); // the end, without a loop
    CHECK_EQ(seq.previous(), 0);
    Sequence loop = s;
    loop.loop = true;
    seq.setSequence(0, loop);
    CHECK_EQ(seq.next(), 0); // after the last, the first
    CHECK(seq.go());
    CHECK_EQ(seq.position(), 0);
    CHECK_EQ(seq.previous(), 1); // and before the first, the last
    CHECK(seq.back());
    CHECK_EQ(seq.position(), 1);
}

void groups()
{
    TestHost host;
    Sequencer seq(host);
    Step group = snapshotStep(10);
    group.actions = {timelineStep(5, Action::Play), timelineStep(6, Action::Play, 0.5)};
    Sequence s;
    s.steps = {group};
    s.loop = true;
    seq.add(s);
    seq.go();
    CHECK(playedAt(host, 5, 0) && host.controlled.size() == 1); // a group: its first action at once
    host.pass(seq, 0.6);
    CHECK(playedAt(host, 6, 1)); // its second after its own pre-wait
    CHECK_EQ(seq.next(), 0);
    CHECK(seq.anyActive()); // a timeline of the group plays: the step is on its way
    seq.stopAll();
    CHECK(!seq.anyActive());
}

void groupedDeadlines()
{
    TestHost host;
    Sequencer seq(host);
    Sequence s;
    Step group;
    for (std::size_t i = 0; i < kMaxGroup; ++i)
        group.actions.push_back(snapshotStep(10 + i % 3, i % 2 ? 0.25 : 0.5));
    s.steps = {group};
    seq.add(s);
    CHECK(seq.nextWake() < 0);
    seq.go();
    CHECK(seq.nextWake() == 0.25);
    seq.advance(0.25);
    CHECK(seq.nextWake() == 0.25);
    CHECK_EQ(host.recalled.size(), kMaxGroup / 2);
    seq.advance(0.25);
    CHECK_EQ(host.recalled.size(), kMaxGroup);
    CHECK(seq.nextWake() < 0);
    for (std::size_t i = 0; i < host.recalled.size(); ++i)
        CHECK_EQ(host.recalled[i], 10 + (2 * (i % (kMaxGroup / 2)) + (i < kMaxGroup / 2 ? 1u : 0u)) % 3);
    host.recalled.clear();
    host.onRecall = [&](std::uint64_t) { seq.stopAll(); };
    seq.goTo(0);
    seq.advance(1);
    CHECK_EQ(host.recalled.size(), std::size_t(1));
}

// A group's actions go in the order of their deadlines, whatever their order in the group and however late the call is
void groupOrder()
{
    TestHost host;
    Sequencer seq(host);
    Step group;
    group.actions = {snapshotStep(10, 5), snapshotStep(11, 2), snapshotStep(12)};
    Sequence s;
    s.steps = {snapshotStep(10), group, timelineStep(5, Action::Stop), timelineStep(6, Action::Stop)};
    seq.add(s);
    seq.setPosition(0);
    seq.go();
    host.pass(seq, 10); // one late call: both deadlines are behind
    CHECK(host.recalled == Ids({12, 11, 10}));
    // A jump past the group leaves what it would have left
    host.recalled.clear();
    seq.setPosition(-1);
    CHECK(seq.goTo(3));
    CHECK(host.recalled == Ids({10, 12, 11, 10}));
}

// The post-wait of a timeline counts from its end, not from the last action of its group
void groupPostWait()
{
    TestHost host;
    host.snapshotSeconds = 1;
    Sequencer seq(host);
    Step group;
    group.next = Continue::AutoFollow;
    group.actions = {timelineStep(5, Action::Play), snapshotStep(10, 10)}; // plays 2 s, then waits 3
    group.actions[0].postWait = 3;
    Sequence s;
    s.steps = {group, snapshotStep(11)};
    seq.add(s);
    seq.go();
    for (int i = 0; i < 108; ++i) host.pass(seq, 0.1);
    CHECK(host.recalled == Ids{10});
    for (int i = 0; i < 4; ++i) host.pass(seq, 0.1);
    CHECK(host.recalled == Ids({10, 11}));
}

void timelines()
{
    // A step that plays a timeline lasts as long as the timeline does: the follow waits for its end, speed and loop edits included
    TestHost host;
    Sequencer seq(host);
    Sequence s;
    Step play = timelineStep(5, Action::Play);
    play.next = Continue::AutoFollow;
    s.steps = {play, snapshotStep(11)};
    seq.add(s);
    seq.go();
    CHECK(playedAt(host, 5, 0));
    host.pass(seq, 1.5);
    CHECK(host.recalled.empty());
    host.remaining[5] += 1; // slowed down meanwhile: one more second to play
    host.pass(seq, 1.0);
    CHECK(host.recalled.empty());
    host.pass(seq, 0.6);
    CHECK(host.recalled == Ids{11});
    // Frozen (infinite): it waits until it moves on and ends
    TestHost frozen;
    Sequencer seq2(frozen);
    Sequence t;
    Step hold = timelineStep(5, Action::Play);
    hold.next = Continue::AutoFollow;
    t.steps = {hold, snapshotStep(11)};
    seq2.add(t);
    seq2.go();
    frozen.remaining[5] = std::numeric_limits<double>::infinity();
    for (int i = 0; i < 5; ++i) frozen.pass(seq2, 10);
    CHECK(frozen.recalled.empty() && seq2.anyActive());
    frozen.remaining[5] = 0.5;
    frozen.pass(seq2, 1);
    CHECK(frozen.recalled == Ids{11});
}

void tracking()
{
    TestHost host;
    Sequencer seq(host);
    Sequence s;
    s.steps = {snapshotStep(10), timelineStep(5, Action::Play), timelineStep(6, Action::Seek), snapshotStep(11), timelineStep(5, Action::Stop),
               snapshotStep(12)};
    Step preset;
    preset.preset = 20;
    s.steps.insert(s.steps.begin() + 5, preset);
    seq.add(s);
    // A jump to step 2 (not the next one): from the last snapshot before it, what the steps before it leave, at once
    CHECK(seq.goTo(2));
    CHECK(host.recalled == Ids{10});
    CHECK(host.controlled.size() == 2 && host.controlled[0].first == 5 && host.controlled[1].first == 6);
    CHECK(host.finished >= 1);
    host.recalled.clear();
    host.controlled.clear();
    // A jump to a snapshot step: nothing before it is played
    CHECK(seq.goTo(3));
    CHECK(host.recalled == Ids{11} && host.controlled.empty());
    host.recalled.clear();
    // A jump to a step after a snapshot: from that snapshot on (11, a stop, the preset), then the step: 12 is itself a snapshot, so none
    CHECK(seq.goTo(6));
    CHECK(host.recalled == Ids{12} && host.presets.empty());
    // The step GO plays next is no jump
    seq.setPosition(0);
    host.recalled.clear();
    host.controlled.clear();
    CHECK(seq.go()); // step 1
    CHECK(host.controlled.size() == 1 && host.recalled.empty());
    // Tracking off: a jump plays only its step
    Sequence off = s;
    off.tracking = false;
    seq.setSequence(0, off);
    host.recalled.clear();
    host.controlled.clear();
    CHECK(seq.goTo(2));
    CHECK(host.recalled.empty() && host.controlled.size() == 1);
    // Edit mode: no tracking, nothing follows
    Sequence edit = s;
    edit.editMode = true;
    seq.setSequence(0, edit);
    host.controlled.clear();
    CHECK(seq.goTo(2));
    CHECK_EQ(host.controlled.size(), 1u);
}

void loadedNext()
{
    TestHost host;
    Sequencer seq(host);
    Sequence s;
    s.steps = {snapshotStep(10), snapshotStep(11), snapshotStep(12)};
    seq.add(s);
    CHECK(seq.loadAsNext(0, 2));
    CHECK_EQ(seq.next(), 2);
    CHECK(!seq.loadAsNext(0, 9) && !seq.loadAsNext(5, 0));
    CHECK(seq.go());
    CHECK(host.recalled == Ids{12}); // the loaded step, not the first
    CHECK_EQ(seq.next(), -1);        // and it is used up
    CHECK(seq.loadAsNext(0, 0));
    CHECK(seq.goTo(1)); // any GO or jump drops it
    CHECK_EQ(seq.next(), 2);
}

void sequences()
{
    TestHost host;
    Sequencer seq(host);
    Sequence a;
    a.name = "A";
    Sequence b;
    b.name = "B";
    b.steps = {snapshotStep(11, 0, 0, true), snapshotStep(12, 1)};
    seq.add(b);
    const std::uint64_t idB = seq.sequenceId(0);
    CHECK(idB != 0);
    a.steps = {snapshotStep(10), sequenceStep(idB)};
    seq.add(a);
    CHECK(seq.indexOfSequence(idB) == 0 && seq.indexOfSequence(999) == -1);
    seq.setCurrent(1);
    CHECK(seq.go() && seq.go()); // A's second step starts B from its first step
    CHECK(host.recalled == Ids({10, 11}));
    CHECK_EQ(seq.positionOf(0), 1); // B's first step follows at once: B is at its second, which waits its pre-wait
    CHECK(seq.active(0) && !seq.active(1)); // A's step is over
    host.pass(seq, 1.2);
    CHECK(host.recalled == Ids({10, 11, 12}));
    CHECK_EQ(seq.current(), 1); // the selection did not move
    // Stopping the selected sequence leaves B's follows
    CHECK(!seq.goById(idB)); // B is at its end, without a loop
    CHECK(seq.goToStepOf(0, 1)); // its last step, from the list, with a pre-wait
    CHECK(seq.active(0));
    CHECK(seq.stopById(idB) && !seq.stopById(999));
    CHECK(!seq.active(0));

    // A sequence that calls itself, or that makes a loop of calls, is not started again
    TestHost h2;
    Sequencer cyc(h2);
    Sequence c1, c2;
    cyc.add(c1);
    cyc.add(c2);
    const std::uint64_t id1 = cyc.sequenceId(0), id2 = cyc.sequenceId(1);
    c1.steps = {sequenceStep(id2)};
    c2.steps = {sequenceStep(id1), snapshotStep(10)};
    cyc.setSequence(0, c1);
    cyc.setSequence(1, c2);
    cyc.setCurrent(0);
    CHECK(cyc.go());
    CHECK(h2.recalled.empty()); // 1 starts 2, whose first step calls 1: refused, and the run ends
    cyc.advance(1);
    CHECK(!cyc.anyActive());
    Sequence selfCall;
    cyc.add(selfCall);
    const std::uint64_t idS = cyc.sequenceId(2);
    selfCall.steps = {sequenceStep(idS), snapshotStep(10)};
    cyc.setSequence(2, selfCall);
    cyc.setCurrent(2);
    CHECK(cyc.go());
    CHECK(h2.recalled.empty() && !cyc.anyActive());

    // An audition (edit mode) plays without its waits, and nothing follows
    TestHost h3;
    Sequencer aud(h3);
    Sequence edit;
    edit.editMode = true;
    edit.steps = {snapshotStep(10, 5, 5, true), snapshotStep(11)};
    aud.add(edit);
    CHECK(aud.go());
    CHECK(h3.recalled == Ids{10});
    aud.advance(30);
    CHECK_EQ(h3.recalled.size(), 1u);
    // A sequence started from an edited one is an audition too
    TestHost h4;
    Sequencer from(h4);
    Sequence waiting;
    waiting.steps = {snapshotStep(11, 5)};
    from.add(waiting);
    Sequence caller;
    caller.editMode = true;
    caller.steps = {sequenceStep(from.sequenceId(0))};
    from.add(caller);
    from.setCurrent(1);
    CHECK(from.go());
    CHECK(h4.recalled == Ids{11}); // at once: no pre-wait
}

void edits()
{
    TestHost host;
    Sequencer seq(host);
    Sequence s;
    s.steps = {snapshotStep(10), snapshotStep(11), snapshotStep(12)};
    seq.add(s);
    seq.goTo(1);
    CHECK_EQ(seq.position(), 1);
    // A step inserted before the playhead: the playhead follows its step
    Sequence edited = seq.sequence(0);
    edited.steps.insert(edited.steps.begin(), snapshotStep(12));
    seq.setSequence(0, edited);
    CHECK_EQ(seq.position(), 2);
    CHECK_EQ(seq.sequence(0).steps.size(), 4u);
    // Its step deleted: GO goes on with the one that followed it, not with the first
    edited = seq.sequence(0);
    edited.steps.erase(edited.steps.begin() + 2);
    seq.setSequence(0, edited);
    CHECK(seq.position() == 1 && seq.next() == 2);
    // A step on its way that is deleted: its run goes with it
    Sequence waiting;
    waiting.steps = {snapshotStep(10, 5), snapshotStep(11)};
    seq.add(waiting);
    seq.setCurrent(1);
    seq.goTo(0);
    CHECK(seq.active(1));
    Sequence cut = seq.sequence(1);
    cut.steps.erase(cut.steps.begin());
    seq.setSequence(1, cut);
    CHECK(!seq.active(1));
    // Removing a sequence: its runs go, the selection moves
    seq.goTo(0);
    seq.remove(1);
    CHECK(!seq.anyActive());
    CHECK_EQ(seq.count(), 1);
    CHECK_EQ(seq.current(), 0);
    seq.remove(0);
    CHECK_EQ(seq.current(), -1);
    CHECK(!seq.go() && seq.next() == -1 && seq.position() == -1);
    // The steps of different sequences have their own runtime ids
    Sequence a, b;
    a.steps = {snapshotStep(10)};
    b.steps = a.steps;
    seq.add(a);
    seq.add(b);
    CHECK(seq.sequence(0).steps[0].runtimeId != seq.sequence(1).steps[0].runtimeId);
    // Notifications
    int changes = 0, moves = 0;
    seq.onChanged = [&] { ++changes; };
    seq.onPositionChanged = [&] { ++moves; };
    seq.setSequence(0, a);
    CHECK(changes == 1);
    seq.go();
    CHECK(moves >= 1);
}

void startup()
{
    TestHost host;
    Sequencer seq(host);
    Sequence s;
    s.steps = {snapshotStep(10), snapshotStep(11), snapshotStep(12)};
    seq.add(s);
    seq.add(s);
    CHECK_EQ(seq.startupSequence(), -1);
    seq.playStartup(); // none: nothing
    CHECK(host.recalled.empty());
    seq.setStartupSequence(1);
    seq.setStartupStep(2);
    seq.playStartup();
    CHECK(host.recalled == Ids{12}); // jumped: nothing of a snapshot before it
    CHECK_EQ(seq.current(), 1);
    // Standing by: the step is made the one GO plays
    host.recalled.clear();
    seq.setStartupGo(false);
    seq.playStartup();
    CHECK(host.recalled.empty());
    CHECK_EQ(seq.next(), 2);
    // A step index past the end is clamped
    seq.setStartupStep(99);
    seq.setStartupGo(true);
    seq.playStartup();
    CHECK(host.recalled == Ids{12});
    // The startup follows a sequence inserted before it, and goes with the one removed
    seq.add(Sequence(), 0);
    CHECK_EQ(seq.startupSequence(), 2);
    seq.remove(2);
    CHECK_EQ(seq.startupSequence(), -1);
}

void beats()
{
    // In beats: the waits are counted at the tempo of the clock when the step starts; a quantized step waits for its line first
    TestHost host;
    host.clock.setBpm(120);
    Sequencer seq(host);
    Sequence s;
    s.beats = true;
    s.steps = {snapshotStep(10, 2), snapshotStep(11)};
    seq.add(s);
    seq.go();
    host.pass(seq, 0.9);
    CHECK(host.recalled.empty()); // 2 beats at 120 BPM: 1 s
    host.pass(seq, 0.2);
    CHECK(host.recalled == Ids{10});
    // A grid on a stopped clock: none
    Sequence q;
    Step grid = snapshotStep(11);
    grid.quantize = 4;
    q.steps = {grid};
    seq.add(q);
    seq.setCurrent(1);
    seq.go();
    CHECK(host.recalled == Ids({10, 11}));
    // A grid on a running clock: waits for the next bar line
    host.clock.start();
    seq.setPosition(-1);
    seq.go();
    CHECK(host.recalled.size() == 2);
    host.pass(seq, 2.5); // a bar of four beats is two seconds at 120 BPM
    CHECK(host.recalled.size() == 3);
}

void hostCallsBack()
{
    // A recall that stops the sequence: what was to follow does not
    TestHost host;
    Sequencer seq(host);
    Sequence s;
    s.steps = {snapshotStep(10, 0, 0, true), snapshotStep(11)};
    seq.add(s);
    host.onRecall = [&](std::uint64_t) { seq.stopAll(); };
    seq.go();
    host.pass(seq, 5);
    CHECK(host.recalled == Ids{10});
    CHECK(!seq.anyActive());
    // A recall that goes on by itself (a GO made by the host): played in the same call
    TestHost host2;
    Sequencer seq2(host2);
    Sequence t;
    t.steps = {snapshotStep(10), snapshotStep(11), snapshotStep(12)};
    seq2.add(t);
    host2.onRecall = [&](std::uint64_t id) {
        if (id == 10) seq2.go();
    };
    seq2.go();
    CHECK(host2.recalled == Ids({10, 11}));
    // A recall that edits the list: the run that depended on it is dropped, nothing crashes
    TestHost host3;
    Sequencer seq3(host3);
    Sequence u;
    u.steps = {snapshotStep(10, 0, 0, true), snapshotStep(11), snapshotStep(12)};
    seq3.add(u);
    host3.onRecall = [&](std::uint64_t) {
        Sequence none;
        seq3.setSequence(0, none);
        seq3.remove(0);
    };
    seq3.go();
    seq3.advance(3);
    CHECK_EQ(seq3.count(), 0);
    // A recall that throws: the host has its exception, and the show goes on
    TestHost host4;
    Sequencer seq4(host4);
    Sequence v;
    v.steps = {snapshotStep(10), snapshotStep(11), snapshotStep(12)};
    seq4.add(v);
    host4.onRecall = [](std::uint64_t id) {
        if (id == 10) throw std::runtime_error("no such device");
    };
    bool told = false;
    try {
        seq4.go();
        seq4.advance(0.1);
    } catch (const std::runtime_error &) {
        told = true;
    }
    CHECK(told);
    seq4.go();
    seq4.advance(0.1);
    CHECK(host4.recalled == Ids({10, 11}));
}

void snapshots()
{
    TestHost host;
    Sequencer seq(host);
    StepFade slow;
    slow.seconds = 12;
    slow.mode = StepFade::Mode::Scale;
    slow.curve = 2;
    slow.rules["*/cat:color"].delay = 1;
    slow.rules["*/cat:color"].time = 6;
    const std::uint64_t id = seq.addProfile("Slow build", slow);
    CHECK(id != 0 && seq.profiles().size() == 1);
    Step plain = snapshotStep(10);
    plain.fade.profile = id;
    const StepFade fromProfile = seq.resolvedFade(plain);
    CHECK(fromProfile.seconds == 12 && fromProfile.mode == StepFade::Mode::Scale && fromProfile.curve == 2 && fromProfile.profile == 0);
    Sequence s;
    s.steps = {plain, snapshotStep(11)};
    seq.add(s);
    seq.go();
    CHECK(host.fades.size() == 1 && host.fades[0].seconds == 12 && host.fades[0].mode == StepFade::Mode::Scale && host.fades[0].profile == 0); // resolved
    // A scaled recall lasts what the host says: the follow waits for it
    TestHost timed;
    Sequencer seq2(timed);
    Step scaled = snapshotStep(10, 0, 0, true);
    scaled.fade.seconds = 4;
    scaled.fade.mode = StepFade::Mode::Scale;
    scaled.fade.curve = 1;
    Sequence t;
    t.steps = {scaled, snapshotStep(11)};
    seq2.add(t);
    seq2.go();
    CHECK(timed.fades.size() == 1 && timed.fades[0].seconds == 4 && timed.fades[0].mode == StepFade::Mode::Scale);
    timed.pass(seq2, 2.5);
    CHECK_EQ(timed.recalled.size(), 1u); // the host says 3 s for a Scale
    timed.pass(seq2, 1);
    CHECK(timed.recalled == Ids({10, 11}));
    // A snapshot of the sequencer's own, now
    CHECK(seq2.requestSnapshot(12));
    CHECK(!seq2.requestSnapshot(99));
    CHECK_EQ(timed.recalled.back(), 12u);
    CHECK(seq2.timing().recall.count >= 1);
    // GO without timing: at once, nothing follows, its fade over
    TestHost cut;
    Sequencer seq3(cut);
    Step follow = snapshotStep(10, 5, 5, true);
    Sequence u;
    u.steps = {follow, snapshotStep(11)};
    seq3.add(u);
    CHECK(seq3.goWithoutTiming());
    CHECK(cut.recalled == Ids{10} && cut.finished >= 1);
    cut.pass(seq3, 20);
    CHECK_EQ(cut.recalled.size(), 1u); // no follow
    CHECK(seq3.backWithoutTiming() == false); // at the first step: nowhere to go back to
    CHECK(seq3.goWithoutTiming());
    CHECK(seq3.backWithoutTiming());
}

void active()
{
    // A GO that leaves something on its way says so, so that whoever moves time starts its clock; one that leaves nothing does not
    TestHost host;
    Sequencer seq(host);
    Sequence s;
    s.steps = {snapshotStep(10, 1), snapshotStep(11)};
    seq.add(s);
    int told = 0;
    seq.onActive = [&] { ++told; };
    seq.go();
    CHECK_EQ(told, 1); // a pre-wait
    host.pass(seq, 2);
    CHECK(!seq.anyActive());
    seq.go();
    CHECK_EQ(told, 1); // a snapshot of no duration: over at once
    // A host that starts a GO from inside a recall, while time moves
    TestHost chained;
    Sequencer other(chained);
    Sequence t;
    t.steps = {snapshotStep(10), snapshotStep(11, 1)};
    other.add(t);
    int again = 0;
    other.onActive = [&] { ++again; };
    chained.onRecall = [&](std::uint64_t id) {
        if (id == 10) other.go();
    };
    other.go();
    CHECK(again >= 1 && other.anyActive());
}

void stepElapsed()
{
    TestHost host;
    Sequencer seq(host);
    Sequence s;
    s.steps = {snapshotStep(10, 0, 3), snapshotStep(11, 1, 0, true)};
    seq.add(s);
    CHECK_EQ(seq.stepElapsed(0), 0.0);
    seq.go();
    host.pass(seq, 1.25);
    CHECK(std::abs(seq.stepElapsed(0) - 1.25) < 1e-9);
    CHECK_EQ(seq.stepElapsed(7), 0.0);
}

void persistence()
{
    TestHost host;
    Sequencer seq(host);
    StepFade f;
    f.seconds = 2;
    const std::uint64_t profile = seq.addProfile("P", f);
    Sequence s;
    s.name = "Show";
    s.steps = {snapshotStep(10, 1, 0.5, true), sequenceStep(7), timelineStep(5, Action::Play)};
    s.steps[0].fade.profile = profile;
    seq.add(s);
    seq.add(Sequence());
    const std::string text = seq.toJson();
    Sequencer other(host);
    CHECK(other.fromJson(text, 1));
    CHECK(other.toJson() == text);
    CHECK_EQ(other.count(), 2);
    CHECK_EQ(other.current(), 1);
    CHECK_EQ(other.profiles().size(), 1u);
    CHECK(other.sequence(0).steps[0].runtimeId != 0);
    CHECK(!other.fromJson("not a document"));
    CHECK_EQ(other.count(), 2); // unchanged
    // The step a loaded step names (7) is not given to a new sequence
    other.add(Sequence());
    CHECK(other.sequenceId(2) > 7);
    // Loading replaces everything and stops what was on its way
    other.setCurrent(0);
    other.goTo(0);
    CHECK(other.fromJson(text, 0));
    CHECK(other.profiles().size() == 1);
    other.clear();
    CHECK(other.count() == 0 && other.profiles().empty() && other.current() == -1);
    // The profiles come with the sequences, whatever the order the text lists them in
    Sequencer third(host);
    CHECK(third.fromJson(R"({"profiles":[{"id":"4","name":"x","seconds":3}],"sequences":[{"id":"1","steps":[{"kind":"snapshot","id":"10","fade":{"profile":"4"}}]}]})", 0));
    CHECK(third.resolvedFade(third.sequence(0).steps[0]).seconds == 3);
}

} // namespace

int main()
{
    go();
    waits();
    chain();
    loops();
    groups();
    groupedDeadlines();
    groupOrder();
    groupPostWait();
    timelines();
    tracking();
    loadedNext();
    sequences();
    edits();
    startup();
    beats();
    hostCallsBack();
    snapshots();
    active();
    stepElapsed();
    persistence();
    return pxs_test::finish("sequencer");
}
