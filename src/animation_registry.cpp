#include <pxs/core/animation/registry.h>

#include "interaction_json.h"

#include <algorithm>
#include <cmath>

namespace pxs::core::animation {

using interaction::json::Json;
namespace ij = interaction::json;

// ---- TreeSink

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
    const tree::Node *node = m_tree.find(path);
    if (!node || !node->get) return false;
    const ValueList list = node->get();
    if (list.empty()) return false;
    const auto number = list.front().number();
    if (!number) return false;
    *value = *number;
    return true;
}

// ---- Registry

bool Registry::set(const std::string &address, Animation animation) { return take(address, std::move(animation), false); }

bool Registry::take(const std::string &address, Animation animation, bool rewind)
{
    if (animation.tracks.size() != 1 || address.empty() || address.size() > interaction::kMaxText) return false;
    if (!m_animations.count(address) && m_animations.size() >= kMaxAnimations) return false;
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
    }
    // One that is on starts with the next frame; one that was playing, brought back by a preset, starts again from where it was
    if (animation.state == timeline::State::Playing) m_starting.insert(address);
    m_animations[address] = std::move(animation);
    return true;
}

bool Registry::remove(const std::string &address)
{
    const auto it = m_animations.find(address);
    if (it == m_animations.end()) return false;
    m_player.clearHistory(0, it->second.id);
    m_starting.erase(address);
    m_animations.erase(it);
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
    for (const auto &entry : m_animations) out.push_back(entry.first);
    return out;
}

void Registry::control(const std::string &address, timeline::Action action, double time, timeline::Loop loop, int repeat, Sink &sink)
{
    const auto it = m_animations.find(address);
    if (it == m_animations.end()) return;
    m_starting.erase(address);
    m_player.control(it->second, action, time, loop, repeat, sink);
}

void Registry::step(double dt, Sink &sink)
{
    for (auto it = m_starting.begin(); it != m_starting.end();) {
        const auto found = m_animations.find(*it);
        if (found != m_animations.end() && found->second.state == timeline::State::Playing) {
            Animation &a = found->second;
            m_player.capture(a, sink);
            m_player.apply(a, 0, sink);
            m_player.fireKeys(a, a.clock, a.clock, true, sink);
        }
        it = m_starting.erase(it);
    }
    for (auto &entry : m_animations)
        if (entry.second.state == timeline::State::Playing) m_player.advance(entry.second, dt, sink);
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
    Registry loaded;
    for (auto e = it->begin(); e != it->end(); ++e) {
        const auto a = animationSnapshotFromJson(ij::dump(e.value()));
        if (!a || !loaded.take(e.key(), *a, false)) return false;
    }
    m_animations = std::move(loaded.m_animations);
    m_starting = std::move(loaded.m_starting);
    m_nextId = loaded.m_nextId;
    m_player.clear();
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
    const auto it = m_animations.find(address);
    if (it == m_animations.end()) return;
    Animation &a = it->second;
    m_player.clearHistory(0, a.id);
    a.clock = 0;
    a.oscillatorOffset = 0;
    a.reversed = false;
    if (a.state == timeline::State::Playing) m_starting.insert(address);
}

} // namespace pxs::core::animation
