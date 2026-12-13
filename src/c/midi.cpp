#include "internal.h"

extern "C" {

// ---- MIDI ----

int pxs_midi_parse(const std::uint8_t *data, std::size_t size, pxs_midi_message *out)
{
    if (!out) return PXS_ERR_ARGUMENT;
    core::midi::Message m;
    if (!core::midi::parse(data, size, m)) return PXS_ERR_MALFORMED;
    out->kind = static_cast<std::int32_t>(m.kind);
    out->channel = m.channel;
    out->number = m.number;
    out->value = m.value;
    return PXS_OK;
}

int pxs_midi_build(int kind, int channel, int number, double value, std::uint8_t **out, std::size_t *size)
{
    if (!out || !size) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        core::midi::Bytes bytes;
        switch (kind) {
        case 0: bytes = core::midi::controlChange(channel, number, value); break;
        case 1: bytes = core::midi::noteOn(channel, number, value); break;
        case 2: bytes = core::midi::noteOff(channel, number); break;
        case 3: bytes = core::midi::pitchBend(channel, value); break;
        case 4: bytes = core::midi::programChange(channel, number); break;
        default: return PXS_ERR_ARGUMENT;
        }
        *out = duplicate(bytes);
        if (!*out) return PXS_ERR_INTERNAL;
        *size = bytes.size();
        return PXS_OK;
    })
}

} // extern "C"
