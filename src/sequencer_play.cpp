// The sequencer playing: GO and its jumps, STOP, and how the steps on their way move on with time.
#include <pxs/core/sequence/sequencer.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace pxs::core::sequence {

namespace {

bool tracksTimeline(const Step &step)
{
    if (step.actions.empty()) return step.timeline && step.action == timeline::Action::Play;
    return std::any_of(step.actions.begin(), step.actions.end(), tracksTimeline);
}

double timelineLeft(const Host &host, const Step &step)
{
    if (step.actions.empty()) return tracksTimeline(step) ? host.timelineRemaining(step.timeline) : 0;
    double remaining = 0;
    for (const Step &action : step.actions) remaining = std::max(remaining, timelineLeft(host, action));
    return remaining;
}

// What a group's timelines played wait after they end: their post-wait
double trackedPostWait(const Step &step)
{
    double post = 0;
    for (const Step &action : step.actions)
        if (tracksTimeline(action)) post = std::max(post, action.postWait);
    return post;
}

} // namespace

// ---- who is current

std::uint64_t Sequencer::epochOf(std::uint64_t owner) const
{
    const auto it = m_epochs.find(owner);
    return m_globalEpoch + (it == m_epochs.end() ? 0 : it->second);
}

bool Sequencer::valid(const Run &r) const { return r.epoch == epochOf(r.sequenceId); }

bool Sequencer::sceneActive(int index) const
{
    const int row = positionOf(index);
    if (row < 0) return false;
    const auto &s = sequence(index);
    const auto scene = m_scenes.find(s.id);
    return scene != m_scenes.end() && row < int(s.steps.size()) && s.steps[size_t(row)].runtimeId == scene->second
        && m_host.permits(s.steps[size_t(row)].control);
}

void Sequencer::revokeScenes()
{
    std::erase_if(m_scenes, [this](const auto &entry) { return !sceneActive(indexOfSequence(entry.first)); });
}

void Sequencer::stopOwner(std::uint64_t owner)
{
    m_scenes.erase(owner);
    ++m_epochs[owner]; // what was started for it and is not over yet is void
    m_runs.erase(std::remove_if(m_runs.begin(), m_runs.end(), [owner](const Run &r) { return r.sequenceId == owner; }), m_runs.end());
}

void Sequencer::stop()
{
    if (m_current >= 0) stopOwner(m_document.sequences[size_t(m_current)].id);
}

void Sequencer::stopSequence(int index)
{
    if (index >= 0 && index < count()) stopOwner(m_document.sequences[size_t(index)].id);
}

bool Sequencer::stopById(std::uint64_t id)
{
    if (indexOfSequence(id) < 0) return false;
    stopOwner(id);
    return true;
}

void Sequencer::stopAll()
{
    m_scenes.clear();
    ++m_globalEpoch;
    m_runs.clear();
}

// ---- what a step lasts, and its run

double Sequencer::stepDuration(const Step &st, double unit) const
{
    if (!st.actions.empty()) {
        double duration = 0;
        for (const Step &action : st.actions) duration = std::max(duration, (action.preWait + action.postWait) * unit + stepDuration(action));
        return duration;
    }
    if (st.sequence) return 0; // starts an independent sequence, which owns its waits and follows
    if (st.preset) return m_host.presetDuration(st.preset, resolvedFade(st), st.presetOverrides);
    if (!st.timeline) return m_host.snapshotDuration(st.snapshot, resolvedFade(st));
    return st.action == timeline::Action::Play ? m_host.timelinePlayTime(st.timeline) : 0;
}

namespace {

double fixedDuration(const Sequencer &seq, const Step &step)
{
    if (step.actions.empty()) return tracksTimeline(step) ? 0 : seq.stepDuration(step);
    double duration = 0;
    for (const Step &action : step.actions) duration = std::max(duration, action.preWait + fixedDuration(seq, action) + action.postWait);
    return duration;
}

} // namespace

Sequencer::Run Sequencer::runOf(const Step &st, int k, bool chain, std::uint64_t owner, const Sequence &s) const
{
    Run r;
    r.step = k;
    r.sequenceId = owner;
    r.target = st;
    r.snapshot = st.timeline ? 0 : st.snapshot;
    // In beats: at the tempo of now. A GO that follows a grid waits for its line first, then the pre-wait counts (a sequence on a timecode
    // clock has no grid: its steps go when the clock says)
    const double quantize = chain && s.clockParam.empty() ? st.quantize : 0.0;
    const auto timing = s.beats || quantize > 0 ? m_host.beatClock().timing(quantize) : BeatClock::Timing{};
    const double unit = s.beats ? timing.secondsPerBeat : 1.0;
    const double grid = timing.wait;
    r.preWait = chain ? std::max(0.0, st.preWait) * unit + grid : 0.0;
    r.postWait = std::max(0.0, st.postWait) * unit;
    r.next = chain ? st.next : Continue::Wait;
    for (Step &action : r.target.actions) { // in seconds from here on; an audition has no waits
        action.preWait = chain ? std::max(0.0, action.preWait) * unit : 0.0;
        action.postWait = chain ? std::max(0.0, action.postWait) * unit : 0.0;
    }
    r.epoch = epochOf(owner);
    return r;
}

// ---- GO

double Sequencer::nextWake() const
{
    if (m_runs.empty()) return -1;
    double next = std::numeric_limits<double>::infinity();
    for (const Run &r : m_runs) {
        if (!r.fired) next = std::min(next, r.preWait - r.elapsed);
        else if (!r.pending.empty()) next = std::min(next, r.pending.front().first - r.elapsed);
        else if (r.tracking || r.trackPending) return 0;
        else next = std::min(next, r.end() - r.elapsed);
    }
    return std::max(0.0, next);
}

bool Sequencer::go() { return goSequence(m_current); }
bool Sequencer::back() { return backSequence(m_current); }

bool Sequencer::goTo(int step, bool chain)
{
    syncClock();
    if (m_current < 0) return false;
    return goToSequence(m_document.sequences[size_t(m_current)].id, step, chain);
}

bool Sequencer::goSequence(int index) { return index >= 0 && index < count() && relativeGo(m_document.sequences[size_t(index)].id, false); }
bool Sequencer::backSequence(int index) { return index >= 0 && index < count() && relativeGo(m_document.sequences[size_t(index)].id, true); }
bool Sequencer::goById(std::uint64_t id) { return relativeGo(id, false); }
bool Sequencer::backById(std::uint64_t id) { return relativeGo(id, true); }
bool Sequencer::cueById(std::uint64_t sequence, std::uint64_t cue)
{
    syncClock();
    return cue && goToSequence(sequence, -1, true, cue);
}

bool Sequencer::goToStepOf(int index, int step)
{
    syncClock();
    return index >= 0 && index < count() && goToSequence(m_document.sequences[size_t(index)].id, step, true);
}

bool Sequencer::relativeGo(std::uint64_t owner, bool back)
{
    syncClock();
    const int index = indexOfSequence(owner);
    if (index < 0) return false;
    const int loaded = back ? -1 : loadedNextOf(index);
    const int step = back ? previousOfIndex(index) : loaded >= 0 ? loaded : nextOfIndex(index);
    return goToSequence(owner, step, !back);
}

// A step with no timing: at once (no pre-wait, nothing following), and straight to its state: the fade of its snapshot or preset, its values' own
// times and delays, are over as it is recalled
bool Sequencer::goWithoutTiming()
{
    const int step = next();
    return step >= 0 && goCut(step);
}

bool Sequencer::backWithoutTiming()
{
    const int step = previous();
    return step >= 0 && goCut(step);
}

bool Sequencer::goCut(int step)
{
    if (!goTo(step, false)) return false;
    m_host.finishRecalls();
    return true;
}

bool Sequencer::goToSequence(std::uint64_t owner, int step, bool chain, std::uint64_t cue)
{
    const auto resolve = [cue](const Sequence &s, int index) {
        if (!cue) return index;
        for (size_t k = 0; k < s.steps.size(); ++k)
            if (s.steps[k].runtimeId == cue) return int(k);
        return -1;
    };
    // Tracking: a jump (not the step GO plays next) first plays at once the steps from the last snapshot before it
    std::vector<Step> before;
    {
        const int index = indexOfSequence(owner);
        if (index >= 0) {
            const Sequence &s = m_document.sequences[size_t(index)];
            const int target = resolve(s, step);
            if (target >= 0 && target < int(s.steps.size()) && !m_host.permits(s.steps[size_t(target)].control)) return false;
            if (!s.editMode && s.tracking && target >= 0 && target < int(s.steps.size()) && target != nextOfIndex(index) &&
                !s.steps[size_t(target)].snapshot) {
                int from = target - 1;
                while (from > 0 && !s.steps[size_t(from)].snapshot) --from;
                for (int k = std::max(0, from); k < target; ++k) before.push_back(s.steps[size_t(k)]);
            }
        }
    }
    if (!before.empty()) playAtOnce(before);
    m_loadedNext.erase(owner); // a GO or a jump: the step loaded as next is used, or left
    int index = indexOfSequence(owner);
    if (index < 0) return false;
    step = resolve(m_document.sequences[size_t(index)], step);
    if (step < 0 || step >= int(m_document.sequences[size_t(index)].steps.size())) return false;
    if (m_document.sequences[size_t(index)].editMode) chain = false;
    if (!chain) m_runs.erase(std::remove_if(m_runs.begin(), m_runs.end(), [owner](const Run &r) { return r.sequenceId == owner; }), m_runs.end());
    m_host.resumeAfterStop(); // a deliberate GO also releases Escape before its pre-wait
    index = indexOfSequence(owner); // the host may have changed the list
    if (index < 0 || step >= int(m_document.sequences[size_t(index)].steps.size())) return false;
    const Sequence &s = m_document.sequences[size_t(index)];
    const Step st = s.steps[size_t(step)];
    Run r = runOf(st, step, chain, owner, s);
    r.duration = stepDuration(st);
    m_runs.push_back(std::move(r));
    m_scenes.erase(owner);
    m_positions[size_t(index)] = step;
    m_stepElapsed[owner] = 0;
    if (m_advancing) m_again = true; // the first step of a GO the host made while time moved: the loop plays it
    else advance(0);                 // else it plays now
    positionChanged();
    if (onActive && !m_runs.empty()) onActive();
    return true;
}

// The steps a jump passes over, each played to its end at once, in order: its snapshot or its preset (their fades and delays over now), its
// timeline told what to do (the timeline then plays on its own time from now)
void Sequencer::playAtOnce(const std::vector<Step> &steps)
{
    for (const Step &st : steps) {
        if (!m_host.permits(st.control)) continue;
        if (!st.actions.empty()) { // as they would have gone: by their pre-waits
            std::vector<Step> actions = st.actions;
            std::stable_sort(actions.begin(), actions.end(), [](const Step &a, const Step &b) { return a.preWait < b.preWait; });
            playAtOnce(actions);
            continue;
        }
        if (st.sequence) continue; // a jump does not start other sequences
        if (st.timeline) {
            m_host.cueTimeline(st);
            continue;
        }
        const bool recalled = st.preset ? m_host.hasPreset(st.preset) && m_host.recallPreset(st.preset, resolvedFade(st), st.presetOverrides)
                                        : m_host.hasSnapshot(st.snapshot) && m_host.recallSnapshot(st.snapshot, resolvedFade(st));
        if (recalled) m_host.finishRecalls();
    }
}

// ---- what a step does to the show

void Sequencer::applyStep(const Step &st)
{
    if (st.timeline) {
        m_host.cueTimeline(st);
        return;
    }
    const std::int64_t start = TimingHistogram::nowNs();
    // A step without its snapshot or preset (gone): the position moves, nothing else
    const bool recalled = st.preset ? m_host.recallPreset(st.preset, resolvedFade(st), st.presetOverrides) : m_host.recallSnapshot(st.snapshot, resolvedFade(st));
    if (recalled) m_timing.recall.add(double(TimingHistogram::nowNs() - start) / 1e6);
}

bool Sequencer::requestSnapshot(std::uint64_t id, const StepFade &fade)
{
    if (!m_host.hasSnapshot(id)) return false;
    const std::int64_t start = TimingHistogram::nowNs();
    const bool recalled = m_host.recallSnapshot(id, resolvedFade(fade));
    if (recalled) m_timing.recall.add(double(TimingHistogram::nowNs() - start) / 1e6);
    return recalled;
}

// ---- time

bool Sequencer::running() const
{
    if (m_current < 0) return false;
    const std::uint64_t owner = m_document.sequences[size_t(m_current)].id;
    return std::any_of(m_runs.begin(), m_runs.end(), [owner](const Run &r) {
        return r.sequenceId == owner && (!r.fired || !r.pending.empty() || (r.next != Continue::Wait && !r.continued));
    });
}

bool Sequencer::active(int index) const
{
    if (index < 0 || index >= count()) return false;
    const std::uint64_t owner = m_document.sequences[size_t(index)].id;
    return std::any_of(m_runs.begin(), m_runs.end(), [owner](const Run &r) { return r.sequenceId == owner; });
}

std::vector<Sequencer::Run> Sequencer::runs() const
{
    std::vector<Run> shown;
    if (m_current < 0) return shown;
    const std::uint64_t owner = m_document.sequences[size_t(m_current)].id;
    for (const Run &r : m_runs)
        if (r.sequenceId == owner) shown.push_back(r);
    return shown;
}

// Each step on its way moves on by dt: its snapshot once its pre-wait is over, the next step's GO when its continuation says so (the time beyond
// it carried over, so that chained waits do not drift). A step is forgotten once its action is over and nothing more comes from it.
void Sequencer::advance(double dt)
{
    if (m_advancing) { // asked by the host from inside a recall: the loop below looks again
        m_again = true;
        return;
    }
    m_advancing = true;
    struct Leave { // the host may throw from a recall: time must go on moving after it
        bool &advancing;
        ~Leave() { advancing = false; }
    } leave{m_advancing};
    dt = std::isfinite(dt) ? std::max(0.0, dt) : 0.0;
    for (auto &entry : m_stepElapsed) entry.second += dt;
    bool moved = false;
    for (int round = 0; round < 256; ++round) { // steps without any wait follow each other in the same call
        m_again = false;
        std::vector<Run> started;
        // A callback may edit the document or stop a sequence. Own each due step,
        // but never copy the parent group or its remaining queue per action.
        struct Dispatch {
            std::uint64_t sequenceId, epoch;
            std::vector<std::uint64_t> callers;
            Step target;
        };
        std::vector<Dispatch> dispatches;
        const auto enqueue = [&](const Run &run, Step target) {
            target.runtimeId = run.target.runtimeId;
            if (!run.target.actions.empty()) target.control = run.target.control;
            dispatches.push_back({run.sequenceId, run.epoch, run.callers, std::move(target)});
        };
        for (Run &r : m_runs) {
            const int index = indexOfSequence(r.sequenceId);
            if (index < 0) continue;
            const Sequence &s = m_document.sequences[size_t(index)];
            const int n = int(s.steps.size());
            if (!m_host.permits(r.target.control)) {
                r.pending.clear();
                r.fired = r.continued = true;
                r.duration = r.preWait = 0;
                r.tracking = false;
                continue;
            }
            r.elapsed += dt;
            if (!r.fired && r.elapsed >= r.preWait) {
                if (r.step == positionOf(index) && !r.target.scene.empty()) m_scenes[r.sequenceId] = r.target.runtimeId;
                r.fired = true;
                m_timing.late.add((r.elapsed - r.preWait) * 1000.0); // how late the caller let it fire
                if (r.target.preset) r.duration = stepDuration(r.target) + r.elapsed - r.preWait;
                if (r.target.timeline) {
                    r.duration = stepDuration(r.target); // where the timeline is now
                    // A late Play starts now, not at the missed pre-wait deadline: keep its full remaining duration before AutoFollow can run
                    if (r.target.action == timeline::Action::Play) r.duration += r.elapsed - r.preWait;
                }
                if (!r.target.actions.empty()) {
                    const double late = r.elapsed - r.preWait;
                    r.duration = stepDuration(r.target) + late;
                    r.fixedDuration = fixedDuration(*this, r.target) + late;
                    r.trackedPost = trackedPostWait(r.target);
                }
                r.trackPending = tracksTimeline(r.target);
                // A group: its actions without a pre-wait now, the others when theirs is over
                if (r.target.actions.empty()) enqueue(r, r.target);
                for (const Step &action : r.target.actions) {
                    if (action.preWait > 0) r.pending.emplace_back(r.preWait + action.preWait, action);
                    else enqueue(r, action);
                }
                std::stable_sort(r.pending.begin(), r.pending.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
            } else if (r.tracking && r.pending.empty()) {
                // Track the timeline's real remaining time while it runs, speed and loop edits included. Freeze the action's duration when
                // playback ends: else elapsed + 0 is recomputed on every call and AutoFollow's post-wait deadline moves forever
                const double remaining = timelineLeft(m_host, r.target);
                const double now = std::max(0.0, r.elapsed - r.preWait);
                r.tracking = remaining > 0;
                // Ended while an action of the group was still waiting: it is noticed only now
                r.trackedEnd = r.tracking ? now + remaining : std::min(now, r.trackedEnd);
                r.duration = std::max(r.fixedDuration, r.trackedEnd + r.trackedPost);
            }
            // A group's actions whose pre-wait is over
            const auto due =
                std::find_if(r.pending.begin(), r.pending.end(), [&r](const auto &action) { return r.elapsed < action.first; });
            for (auto it = r.pending.begin(); it != due; ++it) enqueue(r, std::move(it->second));
            r.pending.erase(r.pending.begin(), due);
            const double at = r.continueAt();
            if (!r.fired || !r.pending.empty() || r.continued || at < 0 || r.elapsed < at) continue;
            r.continued = true;
            const int k = r.step + 1 < n ? r.step + 1 : s.loop ? 0 : -1;
            if (k < 0) continue;
            const Step &st = s.steps[size_t(k)];
            if (!m_host.permits(st.control)) continue;
            Run x = runOf(st, k, true, r.sequenceId, s);
            x.callers = r.callers;
            x.elapsed = r.elapsed - at;
            x.duration = stepDuration(st);
            started.push_back(std::move(x));
        }
        m_runs.erase(std::remove_if(m_runs.begin(), m_runs.end(),
                                    [](const Run &r) {
                                        return r.fired && r.pending.empty() && (r.next == Continue::Wait || r.continued) && r.elapsed >= r.preWait + r.duration;
                                    }),
                     m_runs.end());

        // The snapshots and timelines, in the order of their GO. The host may stop a sequence, or start one, while they are played: each is
        // looked at again before it is played
        if (!dispatches.empty()) m_host.cueFired();
        bool called = false;
        for (const auto &action : dispatches) {
            if (action.epoch != epochOf(action.sequenceId)) continue;
            const int index = indexOfSequence(action.sequenceId);
            if (index < 0) continue;
            const auto &steps = m_document.sequences[size_t(index)].steps;
            if (std::none_of(steps.begin(), steps.end(), [&](const Step &s) { return s.runtimeId == action.target.runtimeId; })) continue;
            const Step &st = action.target;
            if (!m_host.permits(st.control)) continue;
            if (st.sequence) {
                const int sequence = indexOfSequence(st.sequence);
                if (st.sequence == action.sequenceId || action.callers.size() >= 256 ||
                    std::find(action.callers.begin(), action.callers.end(), st.sequence) != action.callers.end() || sequence < 0 ||
                    m_document.sequences[size_t(sequence)].steps.empty())
                    continue;
                const Step target = m_document.sequences[size_t(sequence)].steps.front();
                if (!m_host.permits(target.control)) continue;
                const std::uint64_t owner = st.sequence;
                stopOwner(owner); // Play sequence starts fresh, without an earlier pending follow
                const auto editing = [&](std::uint64_t id) {
                    const int i = indexOfSequence(id);
                    return i >= 0 && m_document.sequences[size_t(i)].editMode;
                };
                const bool audition = editing(action.sequenceId) || editing(owner) || std::any_of(action.callers.begin(), action.callers.end(), editing);
                Run child = runOf(target, 0, !audition, owner, m_document.sequences[size_t(sequence)]);
                child.duration = stepDuration(target);
                child.callers = action.callers;
                child.callers.push_back(action.sequenceId);
                m_runs.push_back(std::move(child));
                m_positions[size_t(sequence)] = 0;
                m_stepElapsed[owner] = 0;
                called = moved = true;
                continue;
            }
            applyStep(st);
        }
        for (Run &r : m_runs) // the Plays are issued: their steps follow the timelines from now on
            if (r.trackPending) {
                r.trackPending = false;
                r.tracking = true;
                r.trackedEnd = std::max(0.0, r.elapsed - r.preWait) + timelineLeft(m_host, r.target);
            }
        if (started.empty() && !called && !m_again) break;
        for (Run &x : started) {
            if (!valid(x)) continue;
            const int index = indexOfSequence(x.sequenceId);
            if (index < 0) continue; // sequence removed while an action fired
            const auto &steps = m_document.sequences[size_t(index)].steps;
            const auto found = std::find_if(steps.begin(), steps.end(), [&](const Step &s) { return s.runtimeId == x.target.runtimeId; });
            if (found == steps.end()) continue;
            x.step = int(found - steps.begin());
            m_scenes.erase(x.sequenceId);
            m_positions[size_t(index)] = x.step;
            m_stepElapsed[x.sequenceId] = x.elapsed;
            m_runs.push_back(std::move(x));
            moved = true;
        }
        dt = 0; // the next round: only what the new steps carry over
    }
    m_advancing = false; // before the host is told: it may move time from there
    if (moved) positionChanged();
}

} // namespace pxs::core::sequence
