#include "internal.h"

extern "C" {

// ---- OSC ----

pxs_osc_packet *pxs_osc_decode(const std::uint8_t *data, std::size_t size, int *status)
{
    if (status) *status = PXS_OK;
    try {
        if (!data || size == 0) {
            if (status) *status = PXS_ERR_ARGUMENT;
            return nullptr;
        }
        auto packet = std::make_unique<pxs_osc_packet>();
        if (!core::osc::decode(data, size, packet->messages)) {
            if (status) *status = PXS_ERR_MALFORMED;
            return nullptr;
        }
        return packet.release();
    } catch (...) {
        if (status) *status = PXS_ERR_INTERNAL;
        return nullptr;
    }
}

void pxs_osc_packet_free(pxs_osc_packet *packet) { delete packet; }

std::size_t pxs_osc_packet_count(const pxs_osc_packet *packet) { return packet ? packet->messages.size() : 0; }

const char *pxs_osc_message_address(const pxs_osc_packet *packet, std::size_t i)
{
    return packet && i < packet->messages.size() ? packet->messages[i].address.c_str() : nullptr;
}

const char *pxs_osc_message_types(const pxs_osc_packet *packet, std::size_t i)
{
    return packet && i < packet->messages.size() ? packet->messages[i].types.c_str() : nullptr;
}

std::size_t pxs_osc_message_argc(const pxs_osc_packet *packet, std::size_t i)
{
    return packet && i < packet->messages.size() ? packet->messages[i].args.size() : 0;
}

int pxs_osc_message_arg(const pxs_osc_packet *packet, std::size_t i, std::size_t k, pxs_value *out)
{
    if (!packet || !out || i >= packet->messages.size() || k >= packet->messages[i].args.size()) return PXS_ERR_ARGUMENT;
    try {
        const core::osc::Value &a = packet->messages[i].args[k];
        std::memset(out, 0, sizeof *out);
        struct Visitor {
            pxs_value &v;
            void operator()(const std::monostate &) const { v.kind = PXS_NIL; }
            void operator()(bool x) const { v.kind = PXS_BOOL; v.boolean = x ? 1 : 0; }
            void operator()(std::int32_t x) const { v.kind = PXS_INT32; v.integer = x; }
            void operator()(std::int64_t x) const { v.kind = PXS_INT64; v.integer = x; }
            void operator()(float x) const { v.kind = PXS_FLOAT; v.number = double(x); }
            void operator()(double x) const { v.kind = PXS_DOUBLE; v.number = x; }
            void operator()(const std::string &x) const { v.kind = PXS_STRING; v.data = reinterpret_cast<const std::uint8_t *>(x.c_str()); v.size = x.size(); }
            void operator()(const core::osc::Blob &x) const { v.kind = PXS_BLOB; v.data = x.data(); v.size = x.size(); }
            void operator()(std::uint32_t x) const { v.kind = PXS_INT64; v.integer = static_cast<std::int64_t>(x); }
        };
        std::visit(Visitor{*out}, a);
        return PXS_OK;
    } catch (...) {
        return PXS_ERR_INTERNAL;
    }
}

int pxs_osc_encode(const char *address, const char *types, const pxs_value *args, std::size_t argc, std::uint8_t **out, std::size_t *size)
{
    if (!address || !out || !size || (argc && !args)) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        core::ValueList values;
        for (std::size_t i = 0; i < argc; ++i) values.push_back(fromC(args[i]));
        core::osc::Message m;
        m.address = address;
        m.types = text(types);
        m.args = tree::toOscArguments(m.types, values);
        const core::osc::Bytes bytes = core::osc::encode(m);
        *out = duplicate(bytes);
        if (!*out) return PXS_ERR_INTERNAL;
        *size = bytes.size();
        return PXS_OK;
    })
}

} // extern "C"
