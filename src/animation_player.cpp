#include <pxs/core/animation/animation.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace pxs::core::animation {
namespace {
constexpr double kNoValueD = std::numeric_limits<double>::quiet_NaN();
}

bool Player::advance(Animation &a, double dt, Sink &sink, std::vector<double> *values)
{
    if (a.state != timeline::State::Playing) return false; // a stopped or paused animation holds where it is
    const double from = a.clock;
    const bool going = a.advance(dt);
    apply(a, dt, sink, values);
    fireKeys(a, from, a.clock, false, sink);
    if (!going) { // over: its last values stay, it is back at its start
        a.state = timeline::State::Stopped;
        a.clock = 0;
        a.oscillatorOffset = 0;
        a.reversed = false;
    }
    return going;
}

void Player::control(Animation &a, timeline::Action action, double time, timeline::Loop loop, int repeat, Sink &sink,
                     std::vector<double> *values)
{
    using timeline::Action;
    if (action == Action::Rewind || action == Action::Stop || action == Action::Seek ||
        (action == Action::Play && a.state == timeline::State::Stopped))
        clearHistory(0, a.id);
    // What the action does to the transport is timeline.h's; around it, what the applications share: the capture, the values set at
    // once, the keys at the start
    const bool placed = a.placed;
    const bool fresh = a.control(action, time, loop, repeat);
    switch (action) {
    case Action::Play:
        if (fresh) capture(a, sink);
        if (fresh || placed) fireKeys(a, a.clock, a.clock, true, sink); // the keys where it starts
        apply(a, 0, sink, values); // its first values now, not a frame later
        break;
    case Action::Rewind:
        capture(a, sink);
        apply(a, 0, sink, values);
        if (a.state == timeline::State::Playing) fireKeys(a, 0, 0, true, sink); // played again from the start
        break;
    case Action::Seek:
        if (fresh) capture(a, sink);
        apply(a, 0, sink, values);
        break;
    default:
        break;
    }
}

void Player::capture(Animation &a, Sink &sink)
{
    for (Track &t : a.tracks) {
        double v = 0;
        const bool current = !t.oscillating && !t.isEvents() && !t.keys.empty() && t.keys.front().isCurrentValue;
        t.captured = current && !t.color && sink.currentNumber(t.holder, t.path, &v) ? v : kNoValueD;
        t.capturedRgb = timeline::kNoColor;
        if (current && t.color) sink.currentColor(t.holder, t.path, &t.capturedRgb);
        if (t.isPoint())
            for (Track &axis : t.axes) {
                const bool axisCurrent = !axis.oscillating && !axis.isEvents() && !axis.keys.empty() && axis.keys.front().isCurrentValue;
                axis.captured = axisCurrent && sink.currentNumber(t.holder, axis.path, &v) ? v : kNoValueD;
            }
    }
}

void Player::apply(const Animation &a, double dt, Sink &sink, std::vector<double> *values)
{
    const double pos = a.position(), played = a.played();
    if (values) values->assign(a.tracks.size(), kNoValueD);
    for (std::size_t index = 0; index < a.tracks.size(); ++index) {
        const Track &t = a.tracks[index];
        if (!t.enabled || t.isEvents()) continue;
        // Its value is computed whether or not it has a destination: it is also at its own address, where interactions read it
        const bool destination = !t.path.empty();
        if (t.isPoint()) {
            std::array<double, 2> v{kNoValueD, kNoValueD};
            for (std::size_t c = 0; c < 2; ++c) {
                const Track &axis = t.axes[c];
                if (axis.enabled && !axis.isEvents())
                    v[c] = filter(filterKey(t.holder, a.id, index, c ? Key::Part::Y : Key::Part::X), axis.filters, axis.valueAt(pos, played), dt, played);
            }
            if (destination && !(t.axes[0].isEvents() && t.axes[1].isEvents())) sink.setPoint(t.holder, t.path, v[0], v[1]);
            continue;
        }
        if (t.color) {
            auto rgb = t.colorAt(pos);
            for (std::size_t c = 0; c < 3; ++c)
                rgb[c] = filter(filterKey(t.holder, a.id, index, Key::Part(std::size_t(Key::Part::Red) + c)), t.filters, rgb[c], dt, played);
            if (destination) sink.setColor(t.holder, t.path, rgb);
            continue;
        }
        const double value = filter(filterKey(t.holder, a.id, index), t.filters, t.valueAt(pos, played), dt, played);
        if (values) (*values)[index] = value;
        if (destination && std::isfinite(value)) sink.setNumber(t.holder, t.path, value);
    }
}

void Player::fireKeys(const Animation &a, double from, double to, bool fromIncluded, Sink &sink)
{
    const double d = a.passDuration(), end = std::min(to, a.length());
    if (!(end >= from)) return;
    // The passes the clock goes through (the last one of a finite count ends at length(): no pass after it)
    const double passes = a.loop == timeline::Loop::Once ? 1 : a.repeat > 0 ? a.repeat : std::numeric_limits<double>::infinity();
    const double first = std::min(std::floor(from / d), passes - 1), last = std::min(std::floor(end / d), passes - 1);
    // The keys of a track of events reached in this step, in the order of the clock
    const auto reached = [&](const Track &t) {
        std::vector<double> fired(t.keys.size(), -1); // a ping-pong's turn: the same key ends one pass and starts the next
        std::vector<std::pair<double, std::size_t>> due;
        for (double pass = first; pass <= last && pass - first < 1000; ++pass) {
            const bool back = a.backwardsAt(pass * d + d / 2);
            for (std::size_t k = 0; k < t.keys.size(); ++k) {
                const double c = pass * d + (back ? d - t.keys[k].t : t.keys[k].t);
                if ((c > from || (fromIncluded && c >= from)) && c <= end && std::abs(c - fired[k]) > 1e-9) {
                    fired[k] = c;
                    due.push_back({c, k});
                }
            }
        }
        std::stable_sort(due.begin(), due.end(), [](const auto &x, const auto &y) { return x.first < y.first; });
        return due;
    };
    for (const Track &t : a.tracks) {
        if (!t.enabled) continue;
        if (t.isPoint()) { // each axis has its own mode: the other one is left alone
            for (std::size_t c = 0; c < 2; ++c) {
                const Track &axis = t.axes[c];
                if (!axis.enabled || !axis.isEvents() || t.path.empty()) continue;
                for (const auto &[time, k] : reached(axis)) {
                    sink.setPoint(t.holder, t.path, c ? kNoValueD : axis.keys[k].v, c ? axis.keys[k].v : kNoValueD);
                    sink.eventFired(a.id, t.holder, axis.path);
                }
            }
            continue;
        }
        // Events fire whatever their target is: the sink takes the key where it goes (no target: nowhere, and that is fine)
        if (!t.isEvents()) continue;
        for (const auto &[time, k] : reached(t)) {
            if (!t.color) sink.setEvent(t.holder, t.path, t.keys[k]);
            else if (!t.path.empty()) sink.setColor(t.holder, t.path, t.keys[k].rgb);
            sink.eventFired(a.id, t.holder, t.path);
        }
    }
}

Player::Key Player::filterKey(std::uint64_t holder, std::uint64_t animation, std::size_t track, Key::Part part)
{
    return {holder, animation, std::uint32_t(track), part};
}

double Player::filter(const Key &key, const std::vector<interaction::Stage> &filters, double raw, double dt, double played)
{
    if (filters.empty() || !std::isfinite(raw)) return raw;
    Runtime &state = m_filters[key];
    if (played < state.played) state.chain.reset(); // it went back: the filters from scratch
    state.played = played;
    if (state.definition != filters) state.definition = filters;
    state.views.resize(state.definition.size());
    for (std::size_t i = 0; i < state.definition.size(); ++i) state.views[i] = filter::StageView::of(state.definition[i]);
    state.chain.input(raw);
    return state.chain.step(state.views, dt).value_or(raw);
}

void Player::clearHistory(std::uint64_t holder, std::uint64_t animation)
{
    for (auto it = m_filters.begin(); it != m_filters.end();) {
        const Key &key = it->first;
        if (animation ? key.animation == animation : (key.holder == holder && key.animation == 0))
            it = m_filters.erase(it);
        else
            ++it;
    }
}

bool Player::signal(const Key &key, double *input, std::vector<double> *stages) const
{
    const auto it = m_filters.find(key);
    if (it == m_filters.end() || !it->second.chain.level()) return false;
    if (input) *input = *it->second.chain.level();
    if (stages) *stages = it->second.chain.stageOutputs();
    return true;
}

} // namespace pxs::core::animation
