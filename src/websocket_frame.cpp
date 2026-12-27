#include <pxs/core/websocket/frame.h>

#include "detail/base64.h"
#include "detail/sha1.h"

#include <algorithm>
#include <utility>

namespace pxs::core::websocket {

std::string acceptKey(std::string_view key)
{
    static constexpr std::string_view guid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    std::string joined(key);
    joined += guid;
    const auto digest = detail::sha1(reinterpret_cast<const std::uint8_t *>(joined.data()), joined.size());
    return detail::base64(digest.data(), digest.size());
}

namespace {

Bytes encodeFrame(int opcode, const std::uint8_t *payload, std::size_t size, const std::uint8_t *key)
{
    const std::size_t lengthBytes = size < 126 ? 0u : size < 65536 ? 2u : 8u;
    const std::size_t header = 2 + lengthBytes + (key ? 4u : 0u);
    if (size > Bytes{}.max_size() - header || (size && !payload)) return {};

    Bytes f(header + size);
    f[0] = static_cast<std::uint8_t>(0x80 | (opcode & 0x0F));
    const auto lengthCode = size < 126 ? size : size < 65536 ? 126u : 127u;
    f[1] = static_cast<std::uint8_t>((key ? 0x80u : 0u) | lengthCode);
    for (std::size_t i = 0; i < lengthBytes; ++i)
        f[1 + lengthBytes - i] = static_cast<std::uint8_t>(std::uint64_t(size) >> (8 * i));

    if (key) {
        std::copy_n(key, 4, f.data() + 2 + lengthBytes);
        for (std::size_t i = 0; i < size; ++i) f[header + i] = static_cast<std::uint8_t>(payload[i] ^ key[i & 3]);
    } else if (size) {
        std::copy_n(payload, size, f.data() + header);
    }
    return f;
}

} // namespace

Bytes encode(int opcode, const std::uint8_t *payload, std::size_t size)
{
    return encodeFrame(opcode, payload, size, nullptr);
}

Bytes encode(int opcode, const Bytes &payload) { return encode(opcode, payload.data(), payload.size()); }

namespace {

DecodeStatus decodeOne(const std::uint8_t *d, std::size_t size, std::uint64_t maxPayload, bool fromClient, Frame &frame,
                       std::size_t &consumed,
                       bool *last = nullptr) // given: a fragment is read too, and whether it is the last of its message
{
    consumed = 0;
    if (size < 2) return DecodeStatus::NeedMore;
    const bool fin = (d[0] & 0x80) != 0;
    const int rsv = d[0] & 0x70;
    const int opcode = d[0] & 0x0F;
    const bool masked = (d[1] & 0x80) != 0;
    std::uint64_t length = d[1] & 0x7F;
    std::size_t pos = 2;
    // Everything the first two bytes decide is checked before waiting for more: a peer must not be able to keep a
    // connection open with a prefix that can never become a valid frame.
    const bool control = opcode >= Close;
    const bool defined = opcode == Continuation || opcode == Text || opcode == Binary || opcode == Close || opcode == Ping ||
                         opcode == Pong;
    if (rsv != 0 || !defined || masked != fromClient) return DecodeStatus::Drop;
    if (last) *last = fin;
    else if (opcode == Continuation || !fin) return DecodeStatus::Drop;
    if (control && (length > 125 || !fin)) return DecodeStatus::Drop;
    if (length == 126) {
        if (size < 4) return DecodeStatus::NeedMore;
        length = (std::uint64_t(d[2]) << 8) | d[3];
        pos = 4;
    } else if (length == 127) {
        if (size < 10) return DecodeStatus::NeedMore;
        length = 0;
        for (std::size_t i = 0; i < 8; ++i) length = (length << 8) | d[2 + i];
        pos = 10;
    }
    if (length > maxPayload) return DecodeStatus::Drop;
    const std::size_t maskAt = pos;
    if (fromClient) pos += 4;
    if (size < pos || std::uint64_t(size - pos) < length) return DecodeStatus::NeedMore; // no pos + length that could overflow
    const std::size_t n = static_cast<std::size_t>(length);
    frame.opcode = opcode;
    frame.payload.resize(n);
    for (std::size_t k = 0; k < n; ++k) frame.payload[k] = static_cast<std::uint8_t>(d[pos + k] ^ (fromClient ? d[maskAt + (k & 3)] : 0));
    consumed = pos + n;
    return DecodeStatus::Frame;
}

} // namespace

DecodeStatus decode(const std::uint8_t *data, std::size_t size, std::uint64_t maxPayload, Frame &frame, std::size_t &consumed)
{
    return decodeOne(data, size, maxPayload, true, frame, consumed);
}

DecodeStatus decodeFromServer(Bytes &buffer, std::uint64_t maxPayload, Frame &frame)
{
    std::size_t consumed = 0;
    const DecodeStatus status = decodeOne(buffer.data(), buffer.size(), maxPayload, false, frame, consumed);
    if (status == DecodeStatus::Frame) buffer.erase(buffer.begin(), buffer.begin() + std::ptrdiff_t(consumed));
    return status;
}

Bytes encodeMasked(int opcode, const std::uint8_t *payload, std::size_t size, std::uint32_t mask)
{
    const std::uint8_t key[4] = {static_cast<std::uint8_t>(mask >> 24), static_cast<std::uint8_t>(mask >> 16),
                                 static_cast<std::uint8_t>(mask >> 8), static_cast<std::uint8_t>(mask)};
    return encodeFrame(opcode, payload, size, key);
}

Bytes encodeMasked(int opcode, const Bytes &payload, std::uint32_t mask) { return encodeMasked(opcode, payload.data(), payload.size(), mask); }

std::string makeKey(const std::uint8_t (&nonce)[16]) { return detail::base64(nonce, 16); }

DecodeStatus decode(Bytes &buffer, std::uint64_t maxPayload, Frame &frame)
{
    std::size_t consumed = 0;
    const DecodeStatus status = decode(buffer.data(), buffer.size(), maxPayload, frame, consumed);
    if (status == DecodeStatus::Frame) buffer.erase(buffer.begin(), buffer.begin() + std::ptrdiff_t(consumed));
    return status;
}

DecodeStatus Reader::next(Bytes &buffer, std::uint64_t maxPayload, Frame &frame)
{
    for (;;) {
        std::size_t consumed = 0;
        bool last = true;
        Frame f;
        // What is left for this message; a control frame may come in the middle of one that is full
        const std::uint64_t left = maxPayload - std::min<std::uint64_t>(maxPayload, m_started.size());
        const bool control = !buffer.empty() && (buffer[0] & 0x08) != 0;
        const DecodeStatus status = decodeOne(buffer.data(), buffer.size(), control ? std::uint64_t{125} : left, true, f, consumed, &last);
        if (status != DecodeStatus::Frame) return status;
        buffer.erase(buffer.begin(), buffer.begin() + std::ptrdiff_t(consumed));
        if (f.opcode >= Close) {
            frame = std::move(f);
            return DecodeStatus::Frame;
        }
        const bool started = m_opcode != Continuation;
        if ((f.opcode == Continuation) != started) return DecodeStatus::Drop; // the end of nothing, or a message inside another
        if (!started) m_opcode = f.opcode;
        m_started.insert(m_started.end(), f.payload.begin(), f.payload.end());
        if (!last) continue;
        frame.opcode = std::exchange(m_opcode, static_cast<int>(Continuation));
        frame.payload = std::exchange(m_started, Bytes());
        return DecodeStatus::Frame;
    }
}

} // namespace pxs::core::websocket
