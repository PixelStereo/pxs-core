#include "cue_player/cue_player.h"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace pxs::apps {

namespace seq = core::sequence;
using core::Value;
using core::ValueList;
using Json = nlohmann::json;

namespace {
constexpr double kWaitRate = 100; // how finely the waits are told, a second
constexpr const char *kClock = "timecode";
} // namespace

CuePlayer::CuePlayer(const std::string &name, const core::app::Options &options, int channels, const Timecode::Settings &timecode)
    : m_app(name, options), m_timecode(m_app, timecode), m_sequencer(*this)
{
    for (int n = 1; n <= channels; ++n) {
        m_channels.push_back(&m_app.number("/channel/" + std::to_string(n), 0, 0, 1));
        m_paths.push_back(m_channels.back()->path());
    }
    m_fade = &m_app.number("/cue/fade", 2, 0, 600);
    m_sequencer.add({});
    m_sequencer.onChanged = [this] { m_follower.setSequences(m_sequencer.document().sequences); };
    m_sequencer.onActive = [this] { wake(); };
    m_sequencer.beforeGo = [this] {
        if (m_timer) m_sequencer.advance(m_clock.tick());
    };
    m_timecode.onTime = [this](const auto &) { chase(); };

    auto &tree = m_app.tree();
    m_app.action("/cue/go", [this] { go(); });
    m_app.action("/cue/back", [this] { m_sequencer.back(); });
    m_app.action("/cue/stop", [this] { m_sequencer.stop(); });
    tree.addAction("/cue/goto", "s", [this](const ValueList &v) { return !v.empty() && goTo(v[0].text()); });
    tree.addAction("/cue/record", "s", [this](const ValueList &v) {
        const bool timed = m_timecode.clock().shown().running;
        return !v.empty() && record({.name = v[0].text(), .fade = *m_fade, .at = timed ? m_timecode.seconds() : -1});
    });
    for (const bool current : {true, false}) {
        auto &node = tree.add(current ? "/cue/current" : "/cue/next");
        node.type = "s";
        node.access = 1;
        node.get = [this, current] { return ValueList{Value(current ? this->current() : next())}; };
    }
    m_sequencer.onPositionChanged = [this] {
        m_app.tree().changed("/cue/current");
        m_app.tree().changed("/cue/next");
    };
}

CuePlayer::~CuePlayer() { m_app.loop().cancel(m_timer); }

// ---- the list

const core::tree::Preset *CuePlayer::look(std::uint64_t id) const
{
    const auto &presets = m_app.library().presets();
    const auto it = std::find_if(presets.begin(), presets.end(), [key = std::to_string(id)](const auto &p) { return p.id == key; });
    return it == presets.end() ? nullptr : &*it;
}

std::string CuePlayer::nameAt(int step) const
{
    const auto &steps = m_sequencer.sequence(0).steps;
    return step >= 0 && step < int(steps.size()) ? steps[std::size_t(step)].description : std::string();
}

int CuePlayer::stepNamed(const std::string &name) const
{
    const auto &steps = m_sequencer.sequence(0).steps;
    const auto it = std::find_if(steps.begin(), steps.end(), [&](const seq::Step &s) { return s.description == name; });
    return it == steps.end() ? -1 : int(it - steps.begin());
}

bool CuePlayer::record(const Cue &cue)
{
    if (cue.name.empty() || stepNamed(cue.name) >= 0 || !m_app.store(cue.name, m_paths)) return false;
    const auto &presets = m_app.library().presets();
    const auto kept = std::find_if(presets.begin(), presets.end(), [&](const auto &p) { return p.name == cue.name; });
    seq::Step step;
    step.preset = std::stoull(kept->id);
    step.description = cue.name;
    step.fade.seconds = cue.fade;
    step.preWait = cue.wait;
    step.at = cue.at;
    step.next = cue.follow ? seq::Continue::AutoFollow : seq::Continue::Wait;
    seq::Sequence list = m_sequencer.sequence(0);
    list.clockParam = kClock;
    list.steps.push_back(std::move(step));
    m_sequencer.setSequence(0, std::move(list));
    m_app.tree().changed("/cue/next");
    return true;
}

bool CuePlayer::goTo(const std::string &name)
{
    const int step = stepNamed(name);
    return step >= 0 && m_sequencer.goTo(step);
}

// ---- time

void CuePlayer::advance(double seconds) { m_sequencer.advance(seconds); }

// The waits move on only while a cue is on its way
void CuePlayer::wake()
{
    if (m_timer) return;
    m_clock.start();
    m_timer = m_app.loop().atRate(kWaitRate, [this] {
        m_sequencer.advance(m_clock.tick());
        if (m_sequencer.anyActive()) return;
        m_app.loop().cancel(m_timer);
        m_timer = 0;
    });
}

void CuePlayer::chase()
{
    const auto now = m_timecode.clock().shown();
    m_follower.advance([&](std::uint64_t, const std::string &) { return m_timecode.seconds(); },
                       [this](std::uint64_t sequence, std::uint64_t cue) { m_sequencer.cueById(sequence, cue); }, !now.running,
                       seq::ClockFollower::Initial::Chase);
}

// ---- what a cue does

bool CuePlayer::recallPreset(std::uint64_t id, const seq::StepFade &fade, const core::tree::Preset &overrides)
{
    const auto *kept = look(id);
    if (kept) m_app.recall(kept->resolved(overrides, fade.seconds, fade.curve));
    return kept != nullptr;
}

double CuePlayer::presetDuration(std::uint64_t id, const seq::StepFade &fade, const core::tree::Preset &overrides) const
{
    const auto *kept = look(id);
    return kept ? kept->resolved(overrides, fade.seconds, fade.curve).duration() : 0;
}

// ---- the project

std::string CuePlayer::toJson() const
{
    return Json{{"version", 1}, {"app", Json::parse(m_app.toJson())}, {"cues", Json::parse(m_sequencer.toJson())}}.dump(1, ' ', false,
                                                                                                                      Json::error_handler_t::replace);
}

bool CuePlayer::load(std::string_view text)
{
    const Json json = Json::parse(text, nullptr, false);
    if (!json.is_object() || json.value("version", Json()) != 1 || !json.contains("app") || !json.contains("cues")) return false;
    auto cues = seq::documentFromJson(json["cues"].dump());
    if (!cues || cues->sequences.size() != 1 || !m_app.load(json["app"].dump())) return false;
    m_sequencer.setDocument(std::move(*cues));
    m_follower.setSequences(m_sequencer.document().sequences);
    return true;
}

} // namespace pxs::apps
