#include "internal.h"

extern "C" {

// ---- DMX ----

int pxs_dmx_encode(const pxs_dmx_frame *f, std::uint8_t **out, std::size_t *size)
{
    if (!f || !out || !size) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        core::dmx::Frame frame;
        frame.sacn = f->sacn != 0;
        frame.universe = f->universe;
        frame.priority = f->priority;
        frame.sequence = static_cast<std::uint8_t>(f->sequence);
        frame.length = f->length;
        frame.terminated = f->terminated != 0;
        frame.cid.assign(f->cid, f->cid + 16);
        std::size_t nameLength = 0;
        while (nameLength < sizeof f->name && f->name[nameLength]) ++nameLength;
        frame.name.assign(f->name, nameLength);
        frame.values.assign(f->values, f->values + 512);
        const core::dmx::Bytes bytes = core::dmx::encode(frame);
        if (bytes.empty()) return PXS_ERR_ARGUMENT;
        *out = duplicate(bytes);
        if (!*out) return PXS_ERR_INTERNAL;
        *size = bytes.size();
        return PXS_OK;
    })
}

int pxs_dmx_decode(const std::uint8_t *data, std::size_t size, int sacn, pxs_dmx_frame *f)
{
    if (!data || !f) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        core::dmx::Frame frame;
        if (!core::dmx::decode(data, size, sacn != 0, frame)) return PXS_ERR_MALFORMED;
        std::memset(f, 0, sizeof *f);
        f->sacn = frame.sacn ? 1 : 0;
        f->universe = frame.universe;
        f->priority = frame.priority;
        f->sequence = frame.sequence;
        f->length = frame.length;
        f->terminated = frame.terminated ? 1 : 0;
        // (memcpy takes no null pointer, even for no bytes: an empty vector's data() may be one)
        if (!frame.cid.empty()) std::memcpy(f->cid, frame.cid.data(), std::min<std::size_t>(frame.cid.size(), 16));
        if (!frame.name.empty()) std::memcpy(f->name, frame.name.data(), std::min<std::size_t>(frame.name.size(), sizeof f->name - 1));
        if (!frame.values.empty()) std::memcpy(f->values, frame.values.data(), std::min<std::size_t>(frame.values.size(), 512));
        return PXS_OK;
    })
}

} // extern "C"
