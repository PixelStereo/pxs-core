#include <pxs/core/dmx/sources.h>

#include <algorithm>

namespace pxs::core::dmx {

namespace {

std::string hex(const Bytes &bytes)
{
    static const char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (std::uint8_t b : bytes) {
        out += digits[b >> 4];
        out += digits[b & 15];
    }
    return out;
}

// An Art-Net sender is its address and port, an sACN source is its CID, each on its universe
std::string keyOf(const Frame &f, const std::string &from, std::uint16_t port)
{
    return std::string(f.sacn ? "sACN" : "Art-Net") + "/" + std::to_string(f.universe) + "/" + (f.sacn ? std::string() : from) + "/" +
           hex(f.cid) + "/" + std::to_string(f.sacn ? 0 : port);
}

std::uint8_t at(const Bytes &values, int channel)
{
    return static_cast<std::size_t>(channel) < values.size() ? values[static_cast<std::size_t>(channel)] : std::uint8_t{0};
}

} // namespace

Sources::Result Sources::ingest(const Frame &f, const std::string &from, std::uint16_t port, std::int64_t now, const OwnTest &own,
                                const std::string &ownLabel)
{
    Result result;
    const std::string key = keyOf(f, from, port);
    if (f.terminated) {
        m_streams.erase(key);
        result.outcome = Outcome::Terminated;
        return result;
    }
    if (m_streams.find(key) == m_streams.end() && m_streams.size() >= kMaxStreams) {
        result.outcome = Outcome::Full;
        return result;
    }
    Stream &s = m_streams[key];
    if (s.packets && now - s.seen < kStaleMs) {
        if (f.sacn) {
            // On 8 signed bits (ANSI E1.31-2018, 6.7.2): 254 after 0 is two packets late, not 254 ahead
            const int ahead = (int(f.sequence) - int(s.frame.sequence) + 256) % 256, diff = ahead < 128 ? ahead : ahead - 256;
            if (diff <= 0 && diff > -20) {
                ++m_reordered;
                result.outcome = Outcome::Reordered;
                return result;
            }
        } else if (f.sequence && s.frame.sequence) {
            const int diff = (int(f.sequence) - int(s.frame.sequence) + 255) % 255;
            if (diff == 0 || diff > 127) {
                ++m_reordered;
                result.outcome = Outcome::Reordered;
                return result;
            }
        }
    }
    ++m_arrival;
    for (int ch = 0; ch < kChannelCount; ++ch) {
        if (!s.packets || at(s.frame.values, ch) != at(f.values, ch)) {
            s.changed[static_cast<std::size_t>(ch)] = m_arrival;
            ++result.changed;
            if (result.firstChanged.size() < 8) result.firstChanged.push_back(ch);
        }
    }
    s.frame = f;
    s.ip = from + (f.sacn ? std::string() : ":" + std::to_string(port));
    if (!s.own && own) s.own = own(f);
    if (s.own && !ownLabel.empty()) s.frame.name = ownLabel;
    s.seen = now;
    ++s.packets;
    result.stream = &s;
    return result;
}

void Sources::prune(std::int64_t now)
{
    for (auto i = m_streams.begin(); i != m_streams.end();) i = now - i->second.seen > kForgetMs ? m_streams.erase(i) : std::next(i);
}

Bytes Sources::merged(bool sacn, int universe, MergeMode mode, bool externalOnly, std::int64_t now, bool *liveOut) const
{
    if (liveOut) *liveOut = false;
    std::vector<const Stream *> candidates;
    int highest = -1;
    for (const auto &entry : m_streams) {
        const Stream &s = entry.second;
        if (s.frame.sacn != sacn || s.frame.universe != universe || !live(s, now) || (externalOnly && s.own)) continue;
        if (s.frame.sacn && s.frame.priority < highest) continue;
        if (s.frame.sacn && s.frame.priority > highest) {
            candidates.clear();
            highest = s.frame.priority;
        }
        candidates.push_back(&s);
    }
    if (candidates.empty()) return {};
    if (liveOut) *liveOut = true;
    Bytes result(kChannelCount, 0);
    std::array<std::uint64_t, kChannelCount> latest{};
    for (const Stream *s : candidates)
        for (int ch = 0; ch < kChannelCount; ++ch) {
            const auto i = static_cast<std::size_t>(ch);
            if (mode == MergeMode::HTP) {
                result[i] = std::max(result[i], at(s->frame.values, ch));
            } else if (s->changed[i] >= latest[i]) {
                result[i] = at(s->frame.values, ch);
                latest[i] = s->changed[i];
            }
        }
    return result;
}

} // namespace pxs::core::dmx
