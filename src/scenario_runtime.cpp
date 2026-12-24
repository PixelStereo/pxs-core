#include <pxs/core/scenario/runtime.h>

#include <string_view>

namespace pxs::core::scenario {

std::optional<double> VariableInputs::input(Id id, const Reading &reading, double value, Time now, bool lasting, bool known)
{
    const auto read = reading.read(value);
    if (!read) return {};
    m_received[id] = {now, lasting};
    if (!reading.smoothing || !known) return read;
    m_targets[id] = *read;
    return {};
}

bool VariableInputs::fresh(Id id, Time now) const
{
    const auto seen = m_received.find(id);
    return seen != m_received.end() && (seen->second.lasting || now - seen->second.time <= kHeartbeat);
}

std::optional<double> VariableInputs::advance(Id id, const Reading &reading, std::optional<double> last, double seconds)
{
    const auto target = m_targets.find(id);
    if (target == m_targets.end()) return {};
    const double goal = target->second;
    const double next = reading.approach(last.value_or(goal), goal, seconds);
    if (next == goal) m_targets.erase(target);
    return next;
}

void VariableInputs::forget(Id id)
{
    m_received.erase(id);
    m_targets.erase(id);
}

void VariableInputs::clear()
{
    m_received.clear();
    m_targets.clear();
}

void Drivers::add(Id id, const animation::Animation &animation)
{
    if (animation.state != timeline::State::Playing) return;
    for (const auto &track : animation.tracks) {
        if (!track.enabled || track.isEvents() || !track.holder || track.path.empty()) continue;
        if (!track.oscillating && track.keys.empty() && !track.isPoint()) continue;
        for (const auto &path : track.drivenPaths()) m_drivers[{track.holder, path}] = id;
    }
}

void Holds::control(Id timeline, const sequence::CueControl &control)
{
    if (control.controlled()) m_controls[timeline] = control;
    else m_controls.erase(timeline);
}

const sequence::CueControl *Holds::controlOf(Id timeline) const
{
    const auto found = m_controls.find(timeline);
    return found == m_controls.end() ? nullptr : &found->second;
}

std::optional<double> Holds::gain(Id timeline, double now) const
{
    const auto found = m_fades.find(timeline);
    return found == m_fades.end() ? std::nullopt : std::optional(found->second.gain(now));
}

void Holds::wrote(const Address &address, Id timeline)
{
    const Key key{address.device, address.path};
    if (timeline && (controlOf(timeline) || fading(timeline))) m_owners[key] = timeline;
    else m_owners.erase(key);
}

void Holds::forget(Id timeline)
{
    m_controls.erase(timeline);
    m_fades.erase(timeline);
    std::erase_if(m_owners, [&](const auto &entry) { return entry.second == timeline; });
}

void Holds::clear()
{
    m_controls.clear();
    m_fades.clear();
    m_owners.clear();
}

std::string presetKey(const Address &address)
{
    const bool rooted = !address.path.empty() && address.path.front() == '/';
    return "/" + std::to_string(address.device) + (rooted ? "" : "/") + address.path;
}

bool isCommand(const Address &address)
{
    const std::string_view path = address.path;
    return address.device == kTimelineHolder && !path.ends_with("/seek") && !path.ends_with("/speed");
}

std::optional<tree::PresetRamp> presetRamp(const CaptureScope::Entry &entry, const tree::Preset &plan, const tree::Preset &overrides)
{
    const std::string key = presetKey(entry.target);
    tree::PresetRamp ramp;
    ramp.target = entry.value;
    if (overrides.values.count(key)) {
        const auto goal = overrides.scalar(key);
        if (!goal) return {};
        ramp.target = *goal;
    }
    ramp.delay = plan.delayAt(key);
    ramp.duration = isCommand(entry.target) ? 0 : plan.timeAt(key);
    ramp.curve = plan.curveAt(key);
    return ramp;
}

} // namespace pxs::core::scenario
