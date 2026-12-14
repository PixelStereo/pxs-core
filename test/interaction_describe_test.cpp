#include "check.h"

#include <pxs/core/interaction/describe.h>

using namespace pxs::core::interaction;

static void labels()
{
    Interaction midi;
    midi.source = Source::Midi;
    midi.midiChannel = 1;
    midi.midiMessage = MidiKind::ControlChange;
    midi.midiNumber = 7;
    CHECK_EQ(label(midi), std::string("MIDI ch 1 CC 7"));
    midi.midiChannel = 0;
    CHECK_EQ(label(midi), std::string("MIDI any ch CC 7"));
    midi.midiMessage = MidiKind::PitchBend;
    CHECK_EQ(label(midi), std::string("MIDI any ch Pitch Bend")); // a pitch bend has no number
    midi.name = "Fader";
    CHECK_EQ(label(midi), std::string("Fader")); // its own name wins

    Interaction audio;
    audio.source = Source::Audio;
    audio.audioFeature = AudioFeature::Band;
    audio.audioLow = 20;
    audio.audioHigh = 200;
    CHECK_EQ(label(audio), std::string("Audio 20–200 Hz"));
    audio.audioInput = true;
    audio.audioFeature = AudioFeature::Hit;
    CHECK_EQ(label(audio), std::string("Audio in hits 20–200 Hz"));
    audio.audioFeature = AudioFeature::Onset;
    CHECK_EQ(label(audio), std::string("Audio in attacks"));
    audio.audioFeature = AudioFeature::Level;
    CHECK_EQ(label(audio), std::string("Audio in level"));

    Interaction key;
    CHECK_EQ(label(key), std::string("Key"));
    key.key = "Space";
    CHECK_EQ(label(key), std::string("Key Space"));
    Interaction osc;
    osc.source = Source::Osc;
    CHECK_EQ(label(osc), std::string("OSC"));
    osc.oscAddress = "/fader";
    CHECK_EQ(label(osc), std::string("OSC /fader"));
    Interaction internal;
    internal.source = Source::Internal;
    internal.id = 3;
    CHECK_EQ(label(internal), std::string("Internal 3"));
}

static void events()
{
    Event e;
    e.source = Source::Midi;
    e.channel = 2;
    e.message = MidiKind::Note;
    e.number = 60;
    CHECK_EQ(describe(e), std::string("MIDI · ch 2 · Note 60"));
    e.message = MidiKind::PitchBend;
    CHECK_EQ(describe(e), std::string("MIDI · ch 2 · Pitch Bend"));
    e = Event{};
    e.source = Source::Osc;
    e.address = "/x";
    CHECK_EQ(describe(e), std::string("OSC /x"));
    e.argument = 2;
    CHECK_EQ(describe(e), std::string("OSC /x [2]"));
    e = Event{};
    e.source = Source::Device;
    e.holder = 9;
    e.address = "/gain";
    CHECK_EQ(describe(e), std::string("Device 9 /gain"));
}

static void names()
{
    CHECK_EQ(sourceName(Source::Midi), std::string("MIDI"));
    CHECK_EQ(conditionOpName(ConditionOp::NotEqual), std::string("≠"));
    CHECK_EQ(conditionOpName(ConditionOp::OutOfRange), std::string("out of range"));
    Stage s = Stage::made(pxs::core::filter::Kind::Average);
    CHECK_EQ(stageName(s), std::string(pxs::core::filter::name(pxs::core::filter::Kind::Average)));
    s.name = "Smooth";
    CHECK_EQ(stageName(s), std::string("Smooth"));
}

static void spans()
{
    const std::pair<double, double> in{0.2, 0.8};
    Stage remap = Stage::remap(0, 1, 10, -10);
    CHECK(stageSpan(remap, in) == (std::pair<double, double>{-10, 10})); // the order of the ends does not matter
    remap.enabled = false;
    CHECK(stageSpan(remap, in) == in); // a disabled stage changes nothing
    Stage clamp = Stage::made(pxs::core::filter::Kind::Clamp);
    clamp.a = 0.9;
    clamp.b = 0.3;
    CHECK(stageSpan(clamp, in) == (std::pair<double, double>{0.3, 0.9}));
    CHECK(stageSpan(Stage::made(pxs::core::filter::Kind::Threshold), in) == (std::pair<double, double>{0, 1}));
    CHECK(stageSpan(Stage::made(pxs::core::filter::Kind::Average), in) == in); // it keeps the range
}

int main()
{
    labels();
    events();
    names();
    spans();
    return pxs_test::finish("interaction_describe");
}
