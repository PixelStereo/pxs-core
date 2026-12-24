#include <pxs/core/scenario/scenario.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace pxs::core::scenario {
using Kind = Decision::Kind;

void CaptureScope::select(const Address &address, bool included)
{
    if (included) m_selected.emplace(address.device, address.path);
    else m_selected.erase({address.device, address.path});
}

bool CaptureScope::contains(const Address &address) const
{
    return mode == Mode::Full || (mode == Mode::Custom && m_selected.contains({address.device, address.path}));
}

CaptureScope::Result CaptureScope::capture(std::span<const Address> available,
    const std::function<std::optional<double>(const Address &)> &read) const
{
    Result result;
    const auto sample = [&](const Address &address) {
        const auto value = read(address);
        if (value && std::isfinite(*value)) result.entries.push_back({address, *value});
        else result.missing.push_back(address);
    };
    if (mode == Mode::Full) {
        for (const auto &address : available) sample(address);
    } else if (mode == Mode::Custom) {
        for (const auto &[id, path] : m_selected) sample({id, path});
    }
    return result;
}

namespace {

// Takes away the nodes nothing leads to, one after the other: what is left has a loop
template <class Key> bool cyclic(const std::multimap<Key, Key> &links)
{
    std::map<Key, std::size_t> incoming;
    for (const auto &[from, to] : links) {
        incoming.try_emplace(from, 0);
        ++incoming[to];
    }
    std::vector<Key> ready;
    for (const auto &[node, count] : incoming)
        if (!count) ready.push_back(node);
    auto remaining = links.size();
    while (!ready.empty()) {
        const auto [first, last] = links.equal_range(ready.back());
        ready.pop_back();
        for (auto it = first; it != last; ++it) {
            --remaining;
            if (--incoming.at(it->second) == 0) ready.push_back(it->second);
        }
    }
    return remaining != 0;
}

} // namespace

bool hasFeedback(std::span<const Rule> rules)
{
    using Key = std::pair<Id, std::string>;
    std::multimap<Key, Key> relays;
    std::multimap<Id, Id> completions;
    for (const auto &rule : rules) {
        if (rule.completed) completions.emplace(rule.completed, rule.timeline);
        else if (!rule.timeline)
            relays.emplace(Key{rule.source.device, rule.source.path}, Key{rule.target.device, rule.target.path});
    }
    return cyclic(relays) || cyclic(completions);
}

bool Reading::sameMapping(const Reading &other) const
{
    Reading same = other;
    same.smoothing = smoothing;
    return *this == same;
}

std::optional<double> Reading::read(double value) const
{
    if (mapping) {
        double ratio = (value - inputLow) / (inputHigh - inputLow);
        if (clamp) ratio = std::clamp(ratio, 0.0, 1.0);
        value = std::lerp(outputLow, outputHigh, ratio);
    }
    return std::isfinite(value) ? std::optional(value) : std::nullopt;
}

double Reading::approach(double last, double goal, double seconds) const
{
    if (smoothing <= 0) return goal;
    const double next = std::lerp(last, goal, -std::expm1(-1000 * seconds / smoothing));
    return std::abs(next - goal) <= 1e-8 * std::max(1.0, std::abs(goal)) ? goal : next;
}

void Graph::setRules(std::vector<Rule> rules)
{
    ++m_revision;
    if (rules == m_rules) return;
    // An identical rule keeps its state: at its place first, then wherever an edit moved it
    std::vector<Runtime> runtime(rules.size());
    std::vector<bool> taken(m_rules.size()), kept(rules.size());
    const auto keep = [&](std::size_t to, std::size_t from) {
        if (taken[from] || rules[to] != m_rules[from]) return;
        runtime[to] = m_runtime[from];
        taken[from] = kept[to] = true;
    };
    for (std::size_t i = 0; i < std::min(rules.size(), m_rules.size()); ++i) keep(i, i);
    for (std::size_t i = 0; i < rules.size(); ++i)
        for (std::size_t from = 0; !kept[i] && from < m_rules.size(); ++from) keep(i, from);
    m_rules = std::move(rules);
    m_runtime = std::move(runtime);
}

void Graph::reset()
{
    ++m_revision;
    m_runtime.assign(m_rules.size(), Runtime{});
}

void Graph::cancelWaiting()
{
    ++m_revision;
    for (auto &runtime : m_runtime) runtime.waiting = false;
}

void Graph::seed(const Address &source, double value)
{
    if (!std::isfinite(value)) return;
    for (std::size_t i = 0; i < m_rules.size(); ++i)
        if (!m_rules[i].completed && m_rules[i].source == source)
            m_runtime[i].high = value >= m_rules[i].threshold;
}

bool Graph::accept(std::size_t i, Time now, Id cause, const Status &status, const Dispatch &dispatch)
{
    const auto revision = m_revision;
    const auto &rule = m_rules[i];
    auto &runtime = m_runtime[i];
    const bool blocked = rule.onlyWhile && status(rule.onlyWhile) != State::Playing;
    if (revision != m_revision) return false;
    if (blocked) {
        dispatch({Kind::Blocked, i, 0, 0, cause});
        return false;
    }
    if (runtime.last >= 0 && now - runtime.last < rule.cooldown) {
        dispatch({Kind::Cooldown, i, 0, 0, cause});
        return false;
    }
    // Debounce accepted input edges, including busy or missing destinations.
    runtime.last = now;
    return true;
}

void Graph::input(const Address &source, double value, Time now, Id cause, const Status &status, const Dispatch &dispatch)
{
    const auto revision = m_revision;
    if (!std::isfinite(value)) return;
    for (std::size_t i = 0; revision == m_revision && i < m_rules.size(); ++i) {
        const auto &rule = m_rules[i];
        if (rule.completed || rule.source != source) continue;
        if (!rule.timeline) {
            if ((enabled && !enabled(i)) || revision != m_revision) continue;
            // Continuous relay values have no edge or debounce, but respect the gate.
            const bool blocked = rule.onlyWhile && status(rule.onlyWhile) != State::Playing;
            if (revision != m_revision) return;
            dispatch({blocked ? Kind::Blocked : Kind::Relay, i, 0, value, cause});
            continue;
        }
        auto &runtime = m_runtime[i];
        const bool high = value >= rule.threshold;
        const bool crossed = rule.edge == Edge::Rising ? high && !runtime.high : !high && runtime.high;
        runtime.high = high;
        if (!crossed || (enabled && !enabled(i)) || revision != m_revision) continue;
        dispatch({Kind::Crossed, i, 0, value, cause});
        if (revision == m_revision && accept(i, now, cause, status, dispatch)) launch(i, cause, status, dispatch);
    }
}

void Graph::completed(Id timeline, Time now, Id cause, const Status &status, const Dispatch &dispatch)
{
    const auto revision = m_revision;
    for (std::size_t i = 0; revision == m_revision && i < m_rules.size(); ++i)
        if (timeline && timeline == m_rules[i].completed && (!enabled || enabled(i))
            && revision == m_revision && accept(i, now, cause, status, dispatch))
            launch(i, cause, status, dispatch);
}

void Graph::launch(std::size_t i, Id cause, const Status &status, const Dispatch &dispatch)
{
    const auto revision = m_revision;
    const auto &rule = m_rules[i];
    const auto target = status(rule.timeline);
    if (revision != m_revision) return;
    const auto other = status(rule.other);
    if (revision != m_revision) return;
    if (target == State::Missing || (rule.mode != Mode::Parallel && (other == State::Missing || rule.timeline == rule.other))) {
        m_runtime[i].waiting = false;
        dispatch({Kind::Missing, i, 0, 0, cause});
        return;
    }
    const bool running = target != State::Stopped;
    if (running && rule.retrigger == Retrigger::Ignore) {
        dispatch({Kind::Busy, i, 0, 0, cause});
        return;
    }
    if ((running && rule.retrigger == Retrigger::Queue) || (rule.mode == Mode::After && other != State::Stopped)) {
        m_runtime[i].waiting = true;
        m_runtime[i].cause = cause;
        dispatch({Kind::Waiting, i, 0, 0, cause});
        return;
    }
    // A direct start supersedes the pending request for this rule.
    m_runtime[i].waiting = false;
    if (rule.mode == Mode::Replace && other != State::Stopped)
        dispatch({Kind::Stop, i, rule.other, 0, cause});
    if (revision != m_revision) return;
    if (running) dispatch({Kind::Stop, i, rule.timeline, 0, cause});
    if (revision != m_revision) return;
    dispatch({Kind::Start, i, rule.timeline, 0, cause});
}

void Graph::advance(const Status &status, const Dispatch &dispatch)
{
    const auto revision = m_revision;
    for (std::size_t i = 0; revision == m_revision && i < m_rules.size(); ++i) {
        auto &runtime = m_runtime[i];
        if (!runtime.waiting) continue;
        const bool disabled = enabled && !enabled(i);
        if (revision != m_revision) return;
        if (disabled) {
            runtime.waiting = false;
            dispatch({Kind::Blocked, i, 0, 0, runtime.cause});
            continue;
        }
        const auto &rule = m_rules[i];
        const auto target = status(rule.timeline);
        if (revision != m_revision) return;
        const auto other = status(rule.other);
        if (revision != m_revision) return;
        if (target == State::Playing || target == State::Paused) continue;
        if (rule.mode == Mode::After && (other == State::Playing || other == State::Paused)) continue;
        const bool blocked = rule.onlyWhile && status(rule.onlyWhile) != State::Playing;
        if (revision != m_revision) return;
        runtime.waiting = false;
        if (blocked) {
            dispatch({Kind::Blocked, i, 0, 0, runtime.cause});
            continue;
        }
        launch(i, runtime.cause, status, dispatch);
    }
}

bool Session::append(Sample sample)
{
    if (m_samples.size() >= capacity || sample.offset < 0 || !std::isfinite(sample.value)
        || !sample.source.device || sample.source.path.empty()
        || (!m_samples.empty() && sample.offset < m_samples.back().offset)) return false;
    m_samples.push_back(std::move(sample));
    return true;
}

void Session::clear()
{
    m_samples.clear();
    rewind();
}

std::span<const Sample> Session::due(Time offset)
{
    const auto first = m_cursor;
    while (m_cursor < m_samples.size() && m_samples[m_cursor].offset <= offset) ++m_cursor;
    return std::span<const Sample>(m_samples).subspan(first, m_cursor - first);
}

} // namespace pxs::core::scenario
