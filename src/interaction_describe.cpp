#include <pxs/core/interaction/describe.h>

#include <algorithm>
#include <cstdio>

namespace pxs::core::interaction {
namespace {

std::string format(const char *pattern, double a, double b)
{
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, pattern, a, b);
    return buffer;
}

} // namespace

std::string sourceName(Source source)
{
    switch (source) {
    case Source::Keyboard: return "Keyboard";
    case Source::Midi: return "MIDI";
    case Source::Osc: return "OSC";
    case Source::Internal: return "Internal";
    case Source::Audio: return "Audio";
    case Source::Device: return "Device";
    }
    return {};
}

std::string midiKindName(MidiKind kind)
{
    switch (kind) {
    case MidiKind::ControlChange: return "CC";
    case MidiKind::Note: return "Note";
    case MidiKind::PitchBend: return "Pitch Bend";
    case MidiKind::ProgramChange: return "Program";
    }
    return {};
}

std::string conditionOpName(ConditionOp op)
{
    switch (op) {
    case ConditionOp::Equal: return "=";
    case ConditionOp::NotEqual: return "≠";
    case ConditionOp::Greater: return ">";
    case ConditionOp::GreaterOrEqual: return "≥";
    case ConditionOp::Less: return "<";
    case ConditionOp::LessOrEqual: return "≤";
    case ConditionOp::InRange: return "in range";
    case ConditionOp::OutOfRange: return "out of range";
    }
    return {};
}

std::string describe(const Event &e)
{
    switch (e.source) {
    case Source::Keyboard: return "Key " + e.address;
    case Source::Midi: {
        std::string s = "MIDI · ch " + std::to_string(e.channel) + " · " + midiKindName(e.message);
        if (e.message != MidiKind::PitchBend) s += " " + std::to_string(e.number);
        return s;
    }
    case Source::Osc: return "OSC " + e.address + (e.argument ? " [" + std::to_string(e.argument) + "]" : std::string());
    case Source::Internal: return "Internal";
    case Source::Audio: return "Audio";
    case Source::Device: return "Device " + std::to_string(e.holder) + " " + e.address;
    }
    return {};
}

std::string label(const Interaction &it)
{
    if (!it.name.empty()) return it.name;
    switch (it.source) {
    case Source::Keyboard: return it.key.empty() ? "Key" : "Key " + it.key;
    case Source::Midi: {
        std::string s = "MIDI " + (it.midiChannel ? "ch " + std::to_string(it.midiChannel) : std::string("any ch")) + " " +
                        midiKindName(it.midiMessage);
        if (it.midiMessage != MidiKind::PitchBend) s += " " + std::to_string(it.midiNumber);
        return s;
    }
    case Source::Osc: return it.oscAddress.empty() ? "OSC" : "OSC " + it.oscAddress;
    case Source::Internal: return "Internal " + std::to_string(it.id);
    case Source::Device: return it.sourcePath.empty() ? "Device" : "Device " + it.sourcePath;
    case Source::Audio: {
        std::string what;
        switch (it.audioFeature) {
        case AudioFeature::Band: what = format("%.0f–%.0f Hz", it.audioLow, it.audioHigh); break;
        case AudioFeature::Level: what = "level"; break;
        case AudioFeature::Hit: what = format("hits %.0f–%.0f Hz", it.audioLow, it.audioHigh); break;
        case AudioFeature::Onset: what = "attacks"; break;
        }
        return (it.audioInput ? "Audio in " : "Audio ") + what;
    }
    }
    return {};
}

std::string stageName(const Stage &stage)
{
    return stage.name.empty() ? std::string(filter::name(stage.kind)) : stage.name;
}

std::pair<double, double> stageSpan(const Stage &stage, std::pair<double, double> input)
{
    if (!stage.enabled) return input;
    switch (stage.kind) {
    case filter::Kind::Remap: return {std::min(stage.c, stage.d), std::max(stage.c, stage.d)};
    case filter::Kind::Clamp: return {std::min(stage.a, stage.b), std::max(stage.a, stage.b)};
    case filter::Kind::Curve:
    case filter::Kind::Steps:
    case filter::Kind::Threshold:
    case filter::Kind::Toggle:
    case filter::Kind::PulseDetection:
    case filter::Kind::Envelope:
    case filter::Kind::Speed:
    case filter::Kind::Physics: return {0.0, 1.0};
    default: return input;
    }
}

} // namespace pxs::core::interaction
