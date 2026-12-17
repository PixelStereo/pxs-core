#include <pxs/core/scenario/scenario.h>

#include <cmath>
#include <utility>

namespace pxs::core::scenario {
using Kind = Decision::Kind;

void Graph::setRules(std::vector<Rule> rules)
{
    m_rules = std::move(rules);
    reset();
}

void Graph::reset()
{
    m_runtime.assign(m_rules.size(), Runtime{});
}

void Graph::cancelWaiting()
{
    for (auto &runtime : m_runtime) runtime.waiting = false;
}

void Graph::seed(const Address &source, double value)
{
    for (std::size_t i = 0; i < m_rules.size(); ++i)
        if (!m_rules[i].completed && m_rules[i].source == source)
            m_runtime[i].high = value >= m_rules[i].threshold;
}

bool Graph::accept(std::size_t i, Time now, Id cause, const Status &status, const Dispatch &dispatch)
{
    const auto &rule = m_rules[i];
    auto &runtime = m_runtime[i];
    if (rule.onlyWhile && status(rule.onlyWhile) != State::Playing) {
        dispatch({Kind::Blocked, i, 0, 0, cause});
        return false;
    }
    if (runtime.last >= 0 && now - runtime.last < rule.cooldown) {
        dispatch({Kind::Cooldown, i, 0, 0, cause});
        return false;
    }
    runtime.last = now;
    return true;
}

void Graph::input(const Address &source, double value, Time now, Id cause, const Status &status, const Dispatch &dispatch)
{
    if (!std::isfinite(value)) return;
    for (std::size_t i = 0; i < m_rules.size(); ++i) {
        const auto &rule = m_rules[i];
        if (rule.completed || rule.source != source) continue;
        if (!rule.timeline) {
            dispatch({Kind::Relay, i, 0, value, cause});
            continue;
        }
        auto &runtime = m_runtime[i];
        const bool high = value >= rule.threshold;
        const bool crossed = rule.edge == Edge::Rising ? high && !runtime.high : !high && runtime.high;
        runtime.high = high;
        if (!crossed) continue;
        dispatch({Kind::Crossed, i, 0, value, cause});
        if (accept(i, now, cause, status, dispatch)) launch(i, cause, status, dispatch);
    }
}

void Graph::completed(Id timeline, Time now, Id cause, const Status &status, const Dispatch &dispatch)
{
    for (std::size_t i = 0; i < m_rules.size(); ++i)
        if (timeline && timeline == m_rules[i].completed && accept(i, now, cause, status, dispatch))
            launch(i, cause, status, dispatch);
}

void Graph::launch(std::size_t i, Id cause, const Status &status, const Dispatch &dispatch)
{
    const auto &rule = m_rules[i];
    const auto target = status(rule.timeline);
    const auto other = status(rule.other);
    if (target == State::Missing || (rule.mode != Mode::Parallel && (other == State::Missing || rule.timeline == rule.other))) {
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
    if (rule.mode == Mode::Replace && other != State::Stopped)
        dispatch({Kind::Stop, i, rule.other, 0, cause});
    if (running) dispatch({Kind::Stop, i, rule.timeline, 0, cause});
    dispatch({Kind::Start, i, rule.timeline, 0, cause});
}

void Graph::advance(const Status &status, const Dispatch &dispatch)
{
    for (std::size_t i = 0; i < m_rules.size(); ++i) {
        auto &runtime = m_runtime[i];
        if (!runtime.waiting) continue;
        const auto &rule = m_rules[i];
        const auto target = status(rule.timeline);
        const auto other = status(rule.other);
        if (target == State::Playing || target == State::Paused) continue;
        if (rule.mode == Mode::After && (other == State::Playing || other == State::Paused)) continue;
        runtime.waiting = false;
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
