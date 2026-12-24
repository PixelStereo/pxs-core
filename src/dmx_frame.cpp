#include <pxs/core/dmx/frame.h>

#include "detail/text.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string_view>
#include <utility>

namespace pxs::core::dmx {
namespace {

int u8(const std::uint8_t *d, std::size_t i) { return d[i]; }
int be(const std::uint8_t *d, std::size_t i) { return (d[i] << 8) | d[i + 1]; }
void put(Bytes &d, std::size_t i, int v)
{
    d[i] = static_cast<std::uint8_t>(v >> 8);
    d[i + 1] = static_cast<std::uint8_t>(v);
}
// An E1.31 PDU: flags 0x7 and a length that runs to the end of the packet
bool pdu(const std::uint8_t *d, std::size_t size, std::size_t i)
{
    return (u8(d, i) & 0xf0) == 0x70 && std::size_t(be(d, i) & 0xfff) == size - i;
}
void place(Bytes &d, std::size_t at, const void *src, std::size_t n)
{
    if (n) std::memcpy(d.data() + at, src, n);
}

constexpr int kHighestSacn = 63999;
constexpr std::size_t kSyncSize = 49;
enum RootVector { RootData = 4, RootExtended = 8 };

// The root and framing layers every sACN packet begins with
Bytes sacnPacket(std::size_t size, RootVector root, int framing, const Bytes &cid)
{
    Bytes d(size, 0);
    put(d, 0, 16);
    place(d, 4, "ASC-E1.17\0\0\0", 12);
    put(d, 16, 0x7000 | (int(size) - 16));
    d[21] = std::uint8_t(root);
    place(d, 22, cid.data(), std::min<std::size_t>(cid.size(), 16));
    put(d, 38, 0x7000 | (int(size) - 38));
    d[43] = std::uint8_t(framing);
    return d;
}
bool isSacn(const std::uint8_t *d, std::size_t size, RootVector root, int framing) // at least 44 bytes
{
    return be(d, 0) == 16 && be(d, 2) == 0 && std::memcmp(d + 4, "ASC-E1.17\0\0\0", 12) == 0 && pdu(d, size, 16) && be(d, 18) == 0 &&
           be(d, 20) == root && pdu(d, size, 38) && be(d, 40) == 0 && be(d, 42) == framing;
}

} // namespace

Bytes encode(const Frame &f)
{
    if (f.universe < (f.sacn ? 1 : 0) || f.universe > (f.sacn ? kHighestSacn : 32767) ||
        (f.sacn && (f.priority < 0 || f.priority > 200 || f.sync < 0 || f.sync > kHighestSacn)))
        return {};
    int n = std::clamp(f.length, 1, kChannelCount);
    if (!f.sacn) n = std::max(2, n + (n & 1)); // Art-Net carries an even number of channels
    const std::size_t count = std::size_t(n);
    Bytes values(count, 0);
    place(values, 0, f.values.data(), std::min(f.values.size(), count));

    if (!f.sacn) {
        Bytes d(18 + count, 0);
        place(d, 0, "Art-Net\0", 8);
        d[9] = 0x50;
        put(d, 10, 14);
        d[12] = f.sequence;
        d[14] = static_cast<std::uint8_t>(f.universe);
        d[15] = static_cast<std::uint8_t>(f.universe >> 8);
        put(d, 16, n);
        place(d, 18, values.data(), count);
        return d;
    }
    const int total = 126 + n; // the three PDUs' lengths follow from it
    Bytes d = sacnPacket(std::size_t(total), RootData, 2, f.cid);
    const std::string_view name = detail::cutUtf8(f.name, 63);
    place(d, 44, name.data(), name.size());
    d[108] = static_cast<std::uint8_t>(f.priority);
    put(d, 109, f.sync);
    d[111] = f.sequence;
    d[112] = static_cast<std::uint8_t>((f.terminated ? 0x40 : 0) | (f.forceSync ? 0x20 : 0));
    put(d, 113, f.universe);
    put(d, 115, 0x7000 | (total - 115));
    d[117] = 2;
    d[118] = 0xa1;
    put(d, 121, 1);
    put(d, 123, n + 1);
    d[125] = f.startCode;
    place(d, 126, values.data(), count);
    return d;
}

bool decode(const std::uint8_t *d, std::size_t size, bool sacn, Frame &out)
{
    if (!d) return false;
    Frame f; // `out` is only written when the packet is valid
    f.sacn = sacn;
    if (!sacn) {
        if (size < 18 || std::memcmp(d, "Art-Net\0", 8) != 0 || u8(d, 8) != 0 || u8(d, 9) != 0x50 || be(d, 10) < 14)
            return false;
        const int n = be(d, 16);
        if (n < 2 || n > 512 || n % 2 || size < 18 + std::size_t(n) || u8(d, 15) > 127) return false;
        f.universe = u8(d, 14) | (u8(d, 15) << 8);
        f.sequence = static_cast<std::uint8_t>(u8(d, 12));
        f.values.assign(d + 18, d + 18 + n);
        f.length = n;
    } else {
        if (size < 126 || !isSacn(d, size, RootData, 2) || !pdu(d, size, 115) || u8(d, 117) != 2 || u8(d, 118) != 0xa1 ||
            be(d, 119) != 0 || be(d, 121) != 1 || u8(d, 125) != 0)
            return false;
        const int n = be(d, 123);
        if (n < 1 || n > 513 || size != 125 + std::size_t(n) || be(d, 113) < 1 || be(d, 113) > kHighestSacn || u8(d, 108) > 200 ||
            be(d, 109) > kHighestSacn || (u8(d, 112) & 0x80))
            return false;
        f.universe = be(d, 113);
        f.priority = u8(d, 108);
        f.sequence = static_cast<std::uint8_t>(u8(d, 111));
        f.terminated = (u8(d, 112) & 0x40) != 0;
        f.sync = be(d, 109);
        f.forceSync = (u8(d, 112) & 0x20) != 0;
        f.cid.assign(d + 22, d + 38);
        const auto *name = d + 44;
        const auto *nameEnd = static_cast<const std::uint8_t *>(std::memchr(name, 0, 64)); // up to the first NUL, 64 bytes at most
        f.name.assign(reinterpret_cast<const char *>(name), nameEnd ? std::size_t(nameEnd - name) : 64);
        f.values.assign(d + 126, d + 126 + (n - 1));
        f.length = n - 1;
    }
    f.values.resize(kChannelCount, 0);
    out = std::move(f);
    return true;
}

bool decode(const Bytes &packet, bool sacn, Frame &frame) { return decode(packet.data(), packet.size(), sacn, frame); }

Bytes encode(const Sync &s)
{
    if (s.universe < 1 || s.universe > kHighestSacn) return {};
    Bytes d = sacnPacket(kSyncSize, RootExtended, 1, s.cid);
    d[44] = s.sequence;
    put(d, 45, s.universe);
    return d;
}

bool decode(const std::uint8_t *d, std::size_t size, Sync &out)
{
    if (!d || size != kSyncSize || !isSacn(d, size, RootExtended, 1) || be(d, 45) < 1 || be(d, 45) > kHighestSacn) return false;
    out = {be(d, 45), d[44], Bytes(d + 22, d + 38)};
    return true;
}

bool decode(const Bytes &packet, Sync &sync) { return decode(packet.data(), packet.size(), sync); }

std::string sacnGroup(int universe)
{
    return "239.255." + std::to_string(universe >> 8) + "." + std::to_string(universe & 255);
}

} // namespace pxs::core::dmx
