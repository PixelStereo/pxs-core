#pragma once
// How an interaction is told to a person: the names of its parts and the one-line label of an interaction, an event, a filter.
// Plain UTF-8 text and no toolkit, so every front end (a Qt panel, a web page, a terminal) reads the same words
#include <pxs/core/interaction/interaction.h>

#include <string>
#include <utility>

namespace pxs::core::interaction {

std::string sourceName(Source source);       // "MIDI", "OSC", "Keyboard"...
std::string midiKindName(MidiKind kind);     // "CC", "Note", "Pitch Bend", "Program"
std::string conditionOpName(ConditionOp op); // "=", "≠", ">", "≥", "<", "≤", "in range", "out of range"

// What came in, in a few words: "MIDI · ch 1 · CC 7", "OSC /fader [0]", "Key Space"
std::string describe(const Event &event);

// What an interaction is called: its own name, else its source: "MIDI ch 1 CC 7", "Audio 20–200 Hz", "Internal 3"
std::string label(const Interaction &interaction);

// A filter stage's display name: its own label, else the filter's
std::string stageName(const Stage &stage);

// The range of values a stage lets out when `input` goes in (a disabled stage changes nothing)
std::pair<double, double> stageSpan(const Stage &stage, std::pair<double, double> input);

} // namespace pxs::core::interaction
