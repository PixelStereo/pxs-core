#include <pxs/core/interaction/bridge.h>

#include "interaction_json.h"

#include <pxs/core/tree/osc_bridge.h>

#include <algorithm>
#include <cmath>

namespace pxs::core::interaction {

namespace {

static_assert(int(MidiKind::ControlChange) == int(midi::Kind::ControlChange) && int(MidiKind::Note) == int(midi::Kind::Note) &&
              int(MidiKind::PitchBend) == int(midi::Kind::PitchBend) && int(MidiKind::ProgramChange) == int(midi::Kind::ProgramChange));

// The same event at 1, then at 0
std::vector<Event> impulse(Event e)
{
    e.value = 1;
    Event end = e;
    end.value = 0;
    return {std::move(e), std::move(end)};
}

bool isWhole(char tag)
{
    return tag == 'i' || tag == 'h';
}

} // namespace

std::vector<Event> eventsOf(const osc::Message &m)
{
    Event base;
    base.source = Source::Osc;
    base.address = m.address;
    if (m.args.empty() || (m.args.size() == 1 && (m.types == "N" || m.types == "I"))) return impulse(std::move(base));
    std::vector<Event> out;
    const std::size_t count = std::min({m.args.size(), m.types.size(), kMaxOscArguments});
    const auto number = [&](std::size_t i) -> std::optional<double> {
        const Value v = tree::fromOsc(m.args[i]);
        return m.types[i] == 'r' || v.is<std::string>() ? std::nullopt : v.number();
    };
    for (std::size_t i = 0; i < count; ++i)
        if (const auto v = number(i); v && std::isfinite(*v)) {
            Event &e = out.emplace_back(base);
            e.argument = int(i);
            e.value = *v;
        }
    Event colour = base;
    if (m.types == "r") {
        const auto rgba = std::uint32_t(tree::fromOsc(m.args[0]).number().value_or(0));
        for (std::size_t c = 0; c < 4; ++c) colour.color[c] = double((rgba >> (24 - 8 * c)) & 0xff) / 255;
        colour.colorComponents = 4;
    } else if ((m.types == "fff" || m.types == "ffff") && out.size() == count) {
        for (std::size_t c = 0; c < count; ++c) colour.color[c] = out[c].value;
        colour.colorComponents = int(count);
    }
    if (colour.colorComponents) {
        colour.value = colour.color[0];
        out.push_back(std::move(colour));
    }
    return out;
}

std::vector<Event> eventsOf(const midi::Message &m, const std::string &port)
{
    Event e;
    e.source = Source::Midi;
    e.port = port;
    e.channel = m.channel;
    e.message = MidiKind(int(m.kind));
    e.number = m.number;
    if (m.kind == midi::Kind::ProgramChange) return impulse(std::move(e));
    e.value = m.value;
    return {std::move(e)};
}

Interaction fromOsc(const std::string &address, int argument)
{
    Interaction it = Interaction::made(Source::Osc);
    it.oscAddress = address;
    it.oscArgument = argument;
    return it;
}

Interaction fromController(int controller, int channel)
{
    Interaction it = Interaction::made(Source::Midi);
    it.midiNumber = controller;
    it.midiChannel = channel;
    return it;
}

bool TreeHost::info(std::uint64_t holder, const std::string &path, Info *out) const
{
    const tree::Node *node = holder ? nullptr : m_tree.find(path);
    if (!node || node->type.size() != 1) return false;
    Info info;
    info.access = node->access;
    const tree::ArgRange range = node->range.empty() ? tree::ArgRange() : node->range.front();
    switch (node->type[0]) {
    case 'f':
    case 'd':
    case 'i':
    case 'h': {
        info.type = isWhole(node->type[0]) ? Info::Type::Int : Info::Type::Float;
        // Without a range: none to hold the value in (Info::within)
        info.min = range.min ? range.min->number().value_or(0) : 0;
        info.max = range.max ? range.max->number().value_or(0) : 0;
        info.step = node->step.value_or(info.type == Info::Type::Int ? 1 : 0.01);
        const std::string kind = node->extendedType.empty() ? std::string() : node->extendedType.front();
        for (int c = 0; c < 4; ++c)
            if (kind == std::string("color.rgb.") + "rgba"[c]) info.colorComponent = c;
        for (int c = 0; c < 2; ++c)
            if (kind == std::string("position.cartesian.") + "xy"[c]) info.pointComponent = c;
        break;
    }
    case 'T':
    case 'F': info.type = Info::Type::Bool; break;
    case 's':
    case 'S':
        info.type = range.vals.empty() ? Info::Type::Text : Info::Type::Choice;
        for (const Value &v : range.vals) info.choices.push_back(v.text());
        break;
    case 'N':
    case 'I': info.type = Info::Type::Trigger; break;
    default: return false;
    }
    *out = std::move(info);
    return true;
}

bool TreeHost::read(std::uint64_t holder, const std::string &path, double *value) const
{
    const tree::Node *node = holder ? nullptr : m_tree.find(path);
    if (!node || !node->get || node->type.size() != 1) return false;
    const ValueList now = node->get();
    if (now.empty()) return false;
    if (!node->range.empty() && !node->range.front().vals.empty() && now.front().is<std::string>()) { // a choice: its place
        const auto &keys = node->range.front().vals;
        const auto at = std::find(keys.begin(), keys.end(), now.front());
        if (at == keys.end()) return false;
        *value = double(at - keys.begin());
        return true;
    }
    const auto number = now.front().number();
    if (!number) return false;
    *value = *number;
    return true;
}

bool TreeHost::write(std::uint64_t holder, const std::string &path, const Value &value)
{
    if (holder) return false;
    if (m_tree.write(path, value.isNil() ? ValueList{} : ValueList{value}) == tree::WriteResult::Rejected) return false;
    if (m_playback) m_playback->cancel(path);
    return true;
}

void TreeHost::sendOsc(const Consequence &c, double sourceValue)
{
    if (!onSend) return;
    osc::Message m;
    m.address = c.oscAddress;
    const auto add = [&m](char tag, const Value &v) {
        m.types += tag;
        m.args.push_back(tree::toOsc(tag, v));
    };
    if (const auto given = json::parse(c.oscArguments.empty() ? std::string_view("[]") : std::string_view(c.oscArguments));
        given && given->is_array())
        for (const auto &v : *given) {
            if (m.args.size() >= kMaxOscArguments) break;
            if (v == "$value") add('f', Value(sourceValue));
            else if (v.is_string()) add('s', Value(v.get<std::string>()));
            else if (v.is_boolean()) add(v.get<bool>() ? 'T' : 'F', Value(v.get<bool>()));
            else if (v.is_number_integer()) add('i', Value(v.get<std::int64_t>()));
            else if (v.is_number()) add('f', Value(v.get<double>()));
        }
    onSend(c.oscDestination, m);
}

} // namespace pxs::core::interaction
