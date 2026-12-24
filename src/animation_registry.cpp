#include <pxs/core/animation/registry.h>

#include "interaction_json.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace pxs::core::animation {

using interaction::json::Json;
namespace ij = interaction::json;

// ---- TreeSink

namespace {
// The number at `index` of a node that holds `count` values (one: the first of however many)
std::optional<double> numberAt(const tree::Tree &tree, const std::string &path, std::size_t index, std::size_t count)
{
    const tree::Node *node = tree.find(path);
    if (!node || !node->get) return std::nullopt;
    const ValueList list = node->get();
    return !list.empty() && (count == 1 || list.size() == count) ? list[index].number() : std::nullopt;
}
} // namespace

bool TreeSink::write(const std::string &path, const ValueList &args)
{
    const tree::Node *node = m_tree.find(path);
    if (!node || node->locked || (m_playback && m_playback->drives(path))) return false;
    return m_tree.write(path, args) != tree::WriteResult::Rejected;
}

bool TreeSink::setNumber(std::uint64_t, const std::string &path, double value) { return write(path, {Value(value)}); }

bool TreeSink::setColor(std::uint64_t, const std::string &path, const std::array<double, 3> &rgb)
{
    if (m_tree.find(path + "/r")) {
        bool wrote = false;
        for (std::size_t c = 0; c < 3; ++c) wrote |= write(path + (c == 0 ? "/r" : c == 1 ? "/g" : "/b"), {Value(rgb[c])});
        return wrote;
    }
    return write(path, {Value(rgb[0]), Value(rgb[1]), Value(rgb[2])});
}

bool TreeSink::setPoint(std::uint64_t, const std::string &path, double x, double y)
{
    if (m_tree.find(path + "/x")) {
        bool wrote = false;
        if (std::isfinite(x)) wrote |= write(path + "/x", {Value(x)});
        if (std::isfinite(y)) wrote |= write(path + "/y", {Value(y)});
        return wrote;
    }
    if (!std::isfinite(x) || !std::isfinite(y)) return false; // one axis of a node that takes both: left alone
    return write(path, {Value(x), Value(y)});
}

bool TreeSink::setEvent(std::uint64_t, const std::string &path, const timeline::Key &key)
{
    const tree::Node *node = m_tree.find(path);
    if (!node) return false;
    if (!key.args.empty()) return write(path, key.args);
    if (node->kind() == tree::Kind::Action) return write(path, {});
    return write(path, {Value(key.v)});
}

bool TreeSink::currentNumber(std::uint64_t, const std::string &path, double *value) const
{
    if (const auto number = numberAt(m_tree, path, 0, 1)) {
        *value = *number;
        return true;
    }
    const bool y = path.ends_with("/y");
    if (m_tree.find(path) || (!y && !path.ends_with("/x"))) return false;
    const auto axis = numberAt(m_tree, path.substr(0, path.size() - 2), y ? 1 : 0, 2); // one node for the two
    if (axis) *value = *axis;
    return axis.has_value();
}

bool TreeSink::currentColor(std::uint64_t, const std::string &path, std::array<double, 3> *rgb) const
{
    static constexpr const char *kParts[] = {"/r", "/g", "/b"};
    const bool apart = m_tree.find(path + "/r") != nullptr;
    std::array<double, 3> read{};
    for (std::size_t c = 0; c < 3; ++c) {
        const auto number = apart ? numberAt(m_tree, path + kParts[c], 0, 1) : numberAt(m_tree, path, c, 3);
        if (!number) return false;
        read[c] = *number;
    }
    *rgb = read;
    return true;
}

// ---- Registry

// What is asked while a step runs is kept and made when it ends (Deferred), so that the step walks the animations as they are and nothing
// is copied to keep them alive. The calls answer what they can know now.

bool Registry::set(const std::string &address, Animation animation) { return take(address, std::move(animation), false); }

bool Registry::acceptable(const std::string &address, const Animation &animation) const
{
    if (animation.tracks.size() != 1 || address.empty() || address.size() > interaction::kMaxText) return false;
    return m_animations.count(address) || m_animations.size() < kMaxAnimations;
}

bool Registry::take(const std::string &address, Animation animation, bool rewind)
{
    if (!acceptable(address, animation)) return false;
    m_deferred.later([this, address, animation = std::move(animation), rewind]() mutable { put(address, std::move(animation), rewind); });
    return true;
}

void Registry::put(const std::string &address, Animation animation, bool rewind)
{
    Track &track = animation.tracks.front();
    track.holder = 0;
    track.path = address;
    for (std::size_t c = 0; c < track.axes.size(); ++c) {
        track.axes[c].holder = 0;
        track.axes[c].path = address + (c ? "/y" : "/x");
    }
    const auto previous = m_animations.find(address);
    animation.id = previous != m_animations.end() ? previous->second.id : m_nextId++;
    m_player.clearHistory(0, animation.id);
    if (rewind && animation.state != timeline::State::Stopped) {
        animation.clock = 0;
        animation.oscillatorOffset = 0;
        animation.reversed = false;
        animation.placed = animation.state == timeline::State::Paused;
    }
    // One that is on starts with the next frame; one that was playing, brought back by a preset, starts again from where it was
    if (animation.state == timeline::State::Playing) m_starting.insert(address);
    m_animations[address] = std::move(animation);
    wake();
}

bool Registry::remove(const std::string &address)
{
    if (!m_animations.count(address)) return false;
    m_deferred.later([this, address] {
        const auto it = m_animations.find(address);
        if (it == m_animations.end()) return; // removed by what was asked before
        m_player.clearHistory(0, it->second.id);
        m_starting.erase(address);
        m_animations.erase(it);
    });
    return true;
}

const Animation *Registry::find(const std::string &address) const
{
    const auto it = m_animations.find(address);
    return it == m_animations.end() ? nullptr : &it->second;
}

std::vector<std::string> Registry::addresses() const
{
    std::vector<std::string> out;
    out.reserve(m_animations.size());
    for (const auto &entry : m_animations) out.push_back(entry.first);
    return out;
}

void Registry::control(const std::string &address, timeline::Action action, double time, timeline::Loop loop, int repeat, Sink &sink)
{
    const auto it = m_animations.find(address);
    if (it == m_animations.end()) return;
    // The writes reach the application, which may remove or replace this very animation: that waits until this call is over
    const Deferred::Pass pass(m_deferred);
    // Made since the last frame, and told something before its first one: it starts first (a Rewind, a Stop or a Seek puts it elsewhere)
    if (m_starting.erase(address) && it->second.state == timeline::State::Playing) {
        if (action == timeline::Action::Seek) m_player.capture(it->second, sink);
        else if (action != timeline::Action::Rewind && action != timeline::Action::Stop) start(it->second, sink);
    }
    m_player.control(it->second, action, time, loop, repeat, sink); // at once: the sink is the caller's
    wake();
}

void Registry::start(Animation &a, Sink &sink)
{
    m_player.capture(a, sink);
    m_player.apply(a, 0, sink);
    m_player.fireKeys(a, a.clock, a.clock, true, sink);
}

bool Registry::playing() const
{
    if (!m_starting.empty()) return true;
    for (const auto &entry : m_animations)
        if (entry.second.state == timeline::State::Playing) return true;
    return false;
}

void Registry::step(double dt, Sink &sink)
{
    // What is written reaches the application, which may add, replace or remove animations from where it is called: those changes wait for
    // the end of this step, so the animations walked here stay where they are
    if (m_deferred.running()) return; // asked from a callback of this very step: the animations move once
    const Deferred::Pass pass(m_deferred);
    const std::set<std::string> starting = std::exchange(m_starting, {});
    for (const std::string &address : starting) {
        const auto found = m_animations.find(address);
        if (found == m_animations.end() || found->second.state != timeline::State::Playing) continue;
        start(found->second, sink);
    }
    for (auto &[address, a] : m_animations)
        if (a.state == timeline::State::Playing) m_player.advance(a, dt, sink);
}

std::string Registry::toJson() const
{
    Json animations = Json::object();
    for (const auto &entry : m_animations) {
        const auto parsed = ij::parse(snapshotToJson(entry.second));
        if (parsed) animations[entry.first] = *parsed;
    }
    return ij::dump(Json{{"animations", std::move(animations)}});
}

bool Registry::load(std::string_view json)
{
    const auto v = ij::parse(json);
    if (!v || !v->is_object()) return false;
    const auto it = v->find("animations");
    if (it == v->end() || !it->is_object() || it->size() > kMaxAnimations) return false;
    Registry loaded; // built apart: all or nothing
    for (auto e = it->begin(); e != it->end(); ++e) {
        const auto a = animationSnapshotFromJson(ij::dump(e.value()));
        if (!a || !loaded.take(e.key(), *a, false)) return false;
    }
    m_deferred.later([this, animations = std::move(loaded.m_animations), starting = std::move(loaded.m_starting), next = loaded.m_nextId]() mutable {
        m_animations = std::move(animations);
        m_starting = std::move(starting);
        m_nextId = next;
        m_player.clear();
        wake();
    });
    return true;
}

std::optional<std::string> Registry::animationJson(const std::string &address) const
{
    const auto it = m_animations.find(address);
    if (it == m_animations.end()) return std::nullopt;
    return snapshotToJson(it->second);
}

bool Registry::setAnimationJson(const std::string &address, const std::string &json, bool rewind)
{
    auto a = animationSnapshotFromJson(json);
    if (!a) a = animationFromJson(json); // a definition only: stopped, as it was written
    return a && take(address, std::move(*a), rewind);
}

void Registry::rewindAnimation(const std::string &address)
{
    m_deferred.later([this, address] {
        const auto it = m_animations.find(address);
        if (it == m_animations.end()) return;
        Animation &a = it->second;
        m_player.clearHistory(0, a.id);
        a.clock = 0;
        a.oscillatorOffset = 0;
        a.reversed = false;
        a.placed = a.state == timeline::State::Paused;
        if (a.state == timeline::State::Playing) m_starting.insert(address);
        wake();
    });
}

} // namespace pxs::core::animation
