// The sequencer's definitions: its sequences and profiles, the selection, the playheads, the startup.
#include <pxs/core/sequence/sequencer.h>

#include <algorithm>
#include <set>

namespace pxs::core::sequence {

double Sequencer::Run::end() const { return std::max(preWait + duration, continueAt()); }

Sequencer::Sequencer(Host &host) : m_host(host) {}

void Sequencer::changed() const
{
    if (onChanged) onChanged();
}

void Sequencer::positionChanged() const
{
    if (onPositionChanged) onPositionChanged();
}

namespace {

void highestSequenceId(const Step &st, std::uint64_t *highest)
{
    *highest = std::max(*highest, st.sequence);
    for (const Step &a : st.actions) highestSequenceId(a, highest);
}

} // namespace

// ---- the document

void Sequencer::setDocument(Document document, int current)
{
    ++m_documentRevision;
    ++m_globalEpoch; // what was on its way is void
    m_runs.clear();
    m_scenes.clear();
    m_loadedNext.clear();
    m_stepElapsed.clear();
    m_epochs.clear();
    // An id each, none twice, and none that a step still names given to another sequence
    std::uint64_t highest = 0;
    for (const Sequence &s : document.sequences) {
        highest = std::max(highest, s.id);
        for (const Step &st : s.steps) highestSequenceId(st, &highest);
    }
    std::set<std::uint64_t> taken;
    for (Sequence &s : document.sequences)
        if (!s.id || !taken.insert(s.id).second) {
            s.id = ++highest;
            taken.insert(s.id);
        }
    m_nextSequenceId = highest + 1;
    for (Sequence &s : document.sequences)
        for (Step &st : s.steps) st.runtimeId = m_nextStepId++;
    std::uint64_t profile = 0;
    for (const TimingProfile &p : document.profiles) profile = std::max(profile, p.id);
    m_nextProfileId = profile + 1;
    m_document = std::move(document);
    m_positions.assign(m_document.sequences.size(), -1);
    m_current = m_document.sequences.empty() ? -1 : std::clamp(current, 0, int(m_document.sequences.size()) - 1);
    m_startupSequence = -1; // chosen by the project once the sequences are in
    m_startupStep = 0;
    m_startupGo = true;
    changed();
    positionChanged();
}

std::string Sequencer::toJson() const { return pxs::core::sequence::toJson(m_document); }

bool Sequencer::fromJson(std::string_view json, int current)
{
    auto document = documentFromJson(json);
    if (!document) return false;
    setDocument(std::move(*document), current);
    return true;
}

void Sequencer::clear() { setDocument(Document(), -1); }

// ---- the sequences

const Sequence &Sequencer::sequence(int i) const
{
    static const Sequence none;
    return i >= 0 && i < count() ? m_document.sequences[size_t(i)] : none;
}

std::uint64_t Sequencer::sequenceId(int index) const { return index >= 0 && index < count() ? m_document.sequences[size_t(index)].id : 0; }

int Sequencer::indexOfSequence(std::uint64_t id) const
{
    for (size_t i = 0; i < m_document.sequences.size(); ++i)
        if (m_document.sequences[i].id == id) return int(i);
    return -1;
}

void Sequencer::setSequence(int i, Sequence s)
{
    if (i < 0 || i >= count()) return;
    Sequence &mine = m_document.sequences[size_t(i)];
    const auto &old = mine.steps;
    const int position = m_positions[size_t(i)];
    std::vector<std::uint64_t> played; // the step played, then those before it
    for (int k = std::min(position, int(old.size()) - 1); k >= 0; --k) played.push_back(old[size_t(k)].runtimeId);
    // The startup step follows its step when steps are inserted, removed or moved before it
    const std::uint64_t startup = i == m_startupSequence && m_startupStep < int(old.size()) ? old[size_t(m_startupStep)].runtimeId : 0;
    const std::uint64_t owner = mine.id;
    if (s.editMode && !mine.editMode) stopOwner(owner);
    s.id = owner;
    mine = std::move(s);
    auto &steps = mine.steps;
    std::set<std::uint64_t> seen;
    for (size_t other = 0; other < m_document.sequences.size(); ++other)
        if (int(other) != i)
            for (const Step &step : m_document.sequences[other].steps) seen.insert(step.runtimeId);
    for (Step &step : steps) {
        if (!step.runtimeId || seen.count(step.runtimeId)) step.runtimeId = m_nextStepId++;
        seen.insert(step.runtimeId);
    }
    for (const Step &step : steps) { // a sequence a step starts is never given again to a new one
        std::uint64_t highest = 0;
        highestSequenceId(step, &highest);
        m_nextSequenceId = std::max(m_nextSequenceId, highest + 1);
    }
    const auto indexOf = [&](std::uint64_t id) {
        for (size_t k = 0; k < steps.size(); ++k)
            if (steps[k].runtimeId == id) return int(k);
        return -1;
    };
    const auto kept = std::find_if(played.begin(), played.end(), [&](std::uint64_t id) { return indexOf(id) >= 0; });
    m_positions[size_t(i)] = kept == played.end() ? -1 : indexOf(*kept);
    if (startup) m_startupStep = std::max(0, indexOf(startup)); // its step deleted: the first
    m_runs.erase(std::remove_if(m_runs.begin(), m_runs.end(), [&](const Run &r) { return r.sequenceId == owner && indexOf(r.target.runtimeId) < 0; }),
                 m_runs.end());
    for (Run &r : m_runs)
        if (r.sequenceId == owner) r.step = indexOf(r.target.runtimeId);
    changed();
}

int Sequencer::add(Sequence s, int at)
{
    if (at < 0 || at > count()) at = count();
    s.id = m_nextSequenceId++;
    for (Step &step : s.steps) {
        step.runtimeId = m_nextStepId++;
        std::uint64_t highest = 0;
        highestSequenceId(step, &highest);
        m_nextSequenceId = std::max(m_nextSequenceId, highest + 1);
    }
    m_document.sequences.insert(m_document.sequences.begin() + at, std::move(s));
    m_positions.insert(m_positions.begin() + at, -1);
    if (m_startupSequence >= at) ++m_startupSequence;
    if (m_current >= at) ++m_current;
    if (m_current < 0) m_current = at;
    changed();
    positionChanged();
    return at;
}

void Sequencer::remove(int i)
{
    if (i < 0 || i >= count()) return;
    const std::uint64_t owner = m_document.sequences[size_t(i)].id;
    stopOwner(owner);
    m_loadedNext.erase(owner);
    m_stepElapsed.erase(owner);
    m_document.sequences.erase(m_document.sequences.begin() + i);
    m_positions.erase(m_positions.begin() + i);
    if (m_startupSequence == i) {
        m_startupSequence = -1;
        m_startupStep = 0;
    } else if (m_startupSequence > i) {
        --m_startupSequence;
    }
    if (m_current == i) m_current = m_document.sequences.empty() ? -1 : std::min(i, count() - 1);
    else if (m_current > i) --m_current;
    changed();
    positionChanged();
}

void Sequencer::setCurrent(int i)
{
    if (i < -1 || i >= count() || i == m_current) return;
    m_current = i; // the selection never interrupts what runs in the background
    positionChanged();
}

bool Sequencer::selectById(std::uint64_t id)
{
    const int index = indexOfSequence(id);
    if (index < 0) return false;
    setCurrent(index);
    return true;
}

// ---- the profiles

void Sequencer::setProfiles(std::vector<TimingProfile> profiles)
{
    m_document.profiles = std::move(profiles);
    for (const TimingProfile &p : m_document.profiles) m_nextProfileId = std::max(m_nextProfileId, p.id + 1);
    changed();
}

std::uint64_t Sequencer::addProfile(const std::string &name, const StepFade &fade)
{
    TimingProfile p;
    p.id = m_nextProfileId++;
    p.name = name;
    p.fade = fade;
    p.fade.profile = 0;
    p.fade.modeSet = false;
    m_document.profiles.push_back(p);
    changed();
    return p.id;
}

// ---- the startup and the playheads

void Sequencer::setStartupSequence(int i)
{
    if (i < -1 || i >= count() || m_startupSequence == i) return;
    m_startupSequence = i;
    changed();
}

void Sequencer::setStartupStep(int step)
{
    step = std::max(0, step);
    if (m_startupStep == step) return;
    m_startupStep = step;
    changed();
}

void Sequencer::setStartupGo(bool go)
{
    if (m_startupGo == go) return;
    m_startupGo = go;
    changed();
}

void Sequencer::playStartup()
{
    if (m_startupSequence < 0 || m_startupSequence >= count()) return;
    const int n = int(m_document.sequences[size_t(m_startupSequence)].steps.size());
    if (n == 0) return;
    const int sequence = m_startupSequence;
    const int step = std::clamp(m_startupStep, 0, n - 1); // its steps may have changed since it was chosen
    setCurrent(sequence);
    if (m_startupGo) goTo(step);
    else setPosition(step - 1); // GO plays it
}

int Sequencer::position() const { return m_current >= 0 ? m_positions[size_t(m_current)] : -1; }

int Sequencer::positionOf(int index) const { return index >= 0 && index < int(m_positions.size()) ? m_positions[size_t(index)] : -1; }

void Sequencer::setPosition(int step)
{
    if (m_current < 0) return;
    const int n = int(m_document.sequences[size_t(m_current)].steps.size());
    m_positions[size_t(m_current)] = std::clamp(step, -1, n - 1);
    positionChanged();
}

// The step GO plays in sequence `index` (-1: none), from its own playhead
int Sequencer::nextOfIndex(int index) const
{
    if (index < 0 || index >= count()) return -1;
    const Sequence &s = m_document.sequences[size_t(index)];
    const int n = int(s.steps.size());
    if (n == 0) return -1;
    const int at = m_positions[size_t(index)];
    if (at + 1 < n) return at + 1;
    return s.loop ? 0 : -1;
}

int Sequencer::previousOfIndex(int index) const
{
    if (index < 0 || index >= count()) return -1;
    const Sequence &s = m_document.sequences[size_t(index)];
    const int n = int(s.steps.size());
    const int at = m_positions[size_t(index)];
    if (n == 0 || at < 0) return -1;
    if (at > 0) return at - 1;
    return s.loop ? n - 1 : -1;
}

int Sequencer::loadedNextOf(int index) const
{
    if (index < 0 || index >= count()) return -1;
    const auto it = m_loadedNext.find(m_document.sequences[size_t(index)].id);
    if (it == m_loadedNext.end()) return -1;
    const auto &steps = m_document.sequences[size_t(index)].steps;
    for (size_t k = 0; k < steps.size(); ++k)
        if (steps[k].runtimeId == it->second) return int(k);
    return -1;
}

int Sequencer::next() const
{
    const int loaded = loadedNextOf(m_current);
    return loaded >= 0 ? loaded : nextOfIndex(m_current);
}

int Sequencer::previous() const { return previousOfIndex(m_current); }

double Sequencer::stepElapsed(int index) const
{
    if (index < 0 || index >= count()) return 0;
    const auto found = m_stepElapsed.find(m_document.sequences[size_t(index)].id);
    return found == m_stepElapsed.end() ? 0 : found->second;
}

bool Sequencer::loadAsNext(int index, int step)
{
    if (index < 0 || index >= count()) return false;
    const Sequence &s = m_document.sequences[size_t(index)];
    if (step < 0 || step >= int(s.steps.size())) return false;
    m_loadedNext[s.id] = s.steps[size_t(step)].runtimeId;
    positionChanged();
    return true;
}

} // namespace pxs::core::sequence
