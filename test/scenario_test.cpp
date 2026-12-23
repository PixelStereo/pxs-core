#include <pxs/core/scenario/scenario.h>

#include <iostream>
#include <limits>

namespace {
using namespace pxs::core::scenario;

bool captureScopes()
{
    const Address a{1, "/gain"}, b{2, "/gain"}, missing{3, "/gain"};
    const Address all[]{a, b, missing};
    CaptureScope scope;
    scope.select(a, true);
    scope.select(a, true);
    scope.select(b, true);
    const auto sample = [](const Address &address) -> std::optional<double> {
        if (address.device == 3) return {};
        if (address.device == 4) return std::numeric_limits<double>::infinity();
        return double(address.device);
    };
    const auto custom = scope.capture({}, sample);
    if (custom.entries.size() != 2 || custom.entries[1].value != 2 || scope.size() != 2) return false;
    scope.mode = CaptureScope::Mode::Empty;
    if (scope.contains(a) || !scope.capture(all, sample).entries.empty()) return false;
    scope.mode = CaptureScope::Mode::Full;
    const auto full = scope.capture(all, sample);
    if (!scope.contains(missing) || full.entries.size() != 2 || full.missing != std::vector<Address>{missing}) return false;
    scope.mode = CaptureScope::Mode::Custom;
    scope.select(b, false);
    scope.select({4, "/gain"}, true);
    if (scope.contains(b) || scope.capture({}, sample).missing.size() != 1) return false;
    scope.clear();
    return scope.size() == 0;
}

bool launchMatrix()
{
    using Kind = Decision::Kind;
    constexpr State states[] = {State::Missing, State::Stopped, State::Paused, State::Playing};
    for (auto mode : {Mode::Parallel, Mode::Replace, Mode::After})
    for (auto policy : {Retrigger::Ignore, Retrigger::Restart, Retrigger::Queue})
    for (auto target : states)
    for (auto other : states)
    for (bool gated : {false, true})
    for (bool completion : {false, true}) {
        Rule rule;
        rule.source = {1, "/level"};
        rule.timeline = 2;
        rule.other = 3;
        rule.onlyWhile = gated ? 4 : 0;
        rule.completed = completion ? 5 : 0;
        rule.mode = mode;
        rule.retrigger = policy;
        Graph graph;
        graph.setRules({rule});
        const auto status = [&](Id id) {
            if (id == 2) return target;
            if (id == 3) return other;
            return State::Stopped;
        };
        std::vector<std::pair<Kind, Id>> actual, expected;
        const auto send = [&](const Decision &d) { actual.emplace_back(d.kind, d.timeline); };
        if (completion) graph.completed(5, 0, 1, status, send);
        else {
            graph.input(rule.source, 1, 0, 1, status, send);
            expected.emplace_back(Kind::Crossed, 0);
        }
        const bool busy = target != State::Stopped;
        if (gated) expected.emplace_back(Kind::Blocked, 0);
        else if (target == State::Missing || (mode != Mode::Parallel && other == State::Missing))
            expected.emplace_back(Kind::Missing, 0);
        else if (busy && policy == Retrigger::Ignore) expected.emplace_back(Kind::Busy, 0);
        else if ((busy && policy == Retrigger::Queue) || (mode == Mode::After && other != State::Stopped))
            expected.emplace_back(Kind::Waiting, 0);
        else {
            if (mode == Mode::Replace && other != State::Stopped) expected.emplace_back(Kind::Stop, 3);
            if (busy) expected.emplace_back(Kind::Stop, 2);
            expected.emplace_back(Kind::Start, 2);
        }
        if (actual != expected) {
            std::cerr << "Unexpected launch for mode " << int(mode) << ", retrigger " << int(policy)
                      << ", target " << int(target) << ", other " << int(other)
                      << ", gated " << gated << ", completion " << completion << '\n';
            return false;
        }
    }
    return true;
}
} // namespace

int main()
{
    if (!captureScopes()) return 12;
    if (!launchMatrix()) return 11;
    Graph graph;
    Rule rule;
    rule.source = {1, "/level"};
    rule.timeline = 2;
    rule.retrigger = Retrigger::Queue;
    rule.cooldown = 0;
    graph.setRules({rule});
    State target = State::Playing;
    const auto status = [&](Id id) { return id == rule.timeline ? target : State::Missing; };
    std::vector<Id> starts;
    const auto send = [&](const Decision &d) {
        if (d.kind == Decision::Kind::Start) starts.push_back(d.cause);
    };
    graph.input(rule.source, 1, 0, 1, status, send);
    graph.input(rule.source, 0, 1, 2, status, send);
    // A new edge arrives between playback ending and the next scheduler tick.
    target = State::Stopped;
    graph.input(rule.source, 1, 2, 3, status, send);
    graph.advance(status, send);
    if (starts != std::vector<Id>{3}) {
        std::cerr << "A superseded queued trigger fired again\n";
        return 1;
    }
    graph.seed(rule.source, std::numeric_limits<double>::quiet_NaN());
    graph.input(rule.source, 1, 3, 4, status, send);
    if (starts.size() != 1) {
        std::cerr << "Invalid seed created a false rising edge\n";
        return 1;
    }
    graph.reset();
    target = State::Playing;
    graph.input(rule.source, 1, 4, 5, status, send);
    target = State::Stopped;
    graph.advance(status, send);
    graph.advance(status, send);
    if (starts != std::vector<Id>{3, 5}) return 2;

    graph.reset();
    graph.input(rule.source, 1, 5, 6, status, [&](const Decision &d) {
        if (d.kind == Decision::Kind::Crossed) graph.setRules({});
        else send(d);
    });
    if (starts.size() != 2) return 3;
    rule.onlyWhile = 3;
    graph.setRules({rule});
    State gate = State::Playing;
    const auto gated = [&](Id id) { return id == 3 ? gate : status(id); };
    target = State::Playing;
    graph.input(rule.source, 1, 6, 7, gated, send);
    graph.input(rule.source, 0, 7, 8, gated, send);
    graph.input(rule.source, 1, 8, 9, gated, send);
    graph.setRules({rule});
    if (!graph.waiting(0)) return 4;
    Rule added = rule; // one put before it, then taken away: it keeps waiting
    added.source = {1, "/other"};
    graph.setRules({added, rule});
    if (graph.waiting(0) || !graph.waiting(1)) return 13;
    graph.setRules({rule});
    if (!graph.waiting(0)) return 14;
    target = gate = State::Stopped;
    Id blocked = 0;
    graph.advance(gated, [&](const Decision &d) {
        if (d.kind == Decision::Kind::Blocked) blocked = d.cause;
        send(d);
    });
    if (blocked != 9 || starts.size() != 2 || graph.waiting(0)) return 5;
    rule.onlyWhile = 0;
    rule.cooldown = 1000;
    graph.setRules({rule});
    graph.input(rule.source, 1, 10, 10, status, send);
    graph.setRules({rule});
    graph.input(rule.source, 0, 11, 11, status, send);
    graph.input(rule.source, 1, 12, 12, status, send);
    if (starts != std::vector<Id>{3, 5, 10}) return 6;
    graph.reset();
    graph.input(rule.source, 1, 20, 13, [&](Id) {
        graph.setRules({});
        return State::Stopped;
    }, send);
    if (starts.size() != 3) return 7;
    Session session;
    if (!session.append({5, rule.source, 1}) || !session.append({5, rule.source, 2})
        || session.append({4, rule.source, 3}) || !session.due(4).empty()) return 8;
    const auto batch = session.due(5);
    if (batch.size() != 2 || batch[0].value != 1 || batch[1].value != 2) return 9;
    session.rewind();
    return session.due(5).size() == 2 ? 0 : 10;
}
