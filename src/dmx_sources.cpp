#include <pxs/core/dmx/sources.h>

#include <algorithm>
#include <utility>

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

// On 8 signed bits (ANSI E1.31-2018, 6.7.2): 254 after 0 is two packets late, not 254 ahead
bool sacnLate(std::uint8_t sequence, std::uint8_t last)
{
    const int ahead = (int(sequence) - int(last) + 256) % 256, diff = ahead < 128 ? ahead : ahead - 256;
    return diff <= 0 && diff > -20;
}

// Art-Net counts from 1 to 255: 0 says "not used"
bool artNetLate(std::uint8_t sequence, std::uint8_t last)
{
    if (!sequence || !last) return false;
    const int diff = (int(sequence) - int(last) + 255) % 255;
    return diff == 0 || diff > 127;
}

} // namespace

Sources::Result Sources::ingest(const Frame &f, const std::string &from, std::uint16_t port, std::int64_t now, const OwnTest &own,
                                const std::string &ownLabel)
{
    Result result;
    const std::string key = keyOf(f, from, port);
    if (f.terminated) {
        m_streams.erase(key);
        m_held.erase(key);
        result.outcome = Outcome::Terminated;
        return result;
    }
    const auto stream = m_streams.find(key);
    const auto held = m_held.find(key);
    const bool known = stream != m_streams.end(), waiting = held != m_held.end();
    if ((!known && m_streams.size() >= kMaxStreams) || (!waiting && m_held.size() >= kMaxStreams)) {
        result.outcome = Outcome::Full;
        return result;
    }
    if (known || waiting) { // after the last one that came, taken or not
        const std::uint8_t last = waiting ? held->second.frame.sequence : stream->second.frame.sequence;
        const std::int64_t seen = waiting ? held->second.at : stream->second.seen;
        if (now - seen < kStaleMs && (f.sacn ? sacnLate(f.sequence, last) : artNetLate(f.sequence, last))) {
            ++m_reordered;
            result.outcome = Outcome::Reordered;
            return result;
        }
    }
    Arrival arrival{f, from, port, (known && stream->second.own) || (own && own(f)), ownLabel, now};
    if (waits(f, now)) {
        if (known) stream->second.seen = now; // it is there: its levels stay until the Sync packet
        m_held.insert_or_assign(key, std::move(arrival));
        result.outcome = Outcome::Held;
        return result;
    }
    if (waiting) m_held.erase(held);
    return take(key, arrival, now);
}

Sources::Result Sources::take(const std::string &key, const Arrival &a, std::int64_t now)
{
    Result result;
    const Frame &f = a.frame;
    Stream &s = m_streams[key];
    ++m_arrival;
    for (int ch = 0; ch < kChannelCount; ++ch) {
        if (!s.packets || at(s.frame.values, ch) != at(f.values, ch)) {
            s.changed[static_cast<std::size_t>(ch)] = m_arrival;
            ++result.changed;
            if (result.firstChanged.size() < 8) result.firstChanged.push_back(ch);
        }
    }
    s.frame = f;
    s.ip = a.from + (f.sacn ? std::string() : ":" + std::to_string(a.port));
    s.own = a.own;
    if (s.own && !a.ownLabel.empty()) s.frame.name = a.ownLabel;
    s.seen = now;
    ++s.packets;
    result.stream = &s;
    return result;
}

bool Sources::waits(const Frame &f, std::int64_t now) const
{
    const auto sync = f.sync ? m_syncs.find(f.sync) : m_syncs.end();
    return sync != m_syncs.end() && (!f.forceSync || now - sync->second.seen < kStaleMs);
}

std::set<int> Sources::syncUniverses() const
{
    std::set<int> named;
    for (const auto &entry : m_streams) named.insert(entry.second.frame.sync);
    for (const auto &entry : m_held) named.insert(entry.second.frame.sync);
    named.erase(0);
    return named;
}

std::set<int> Sources::synchronize(const Sync &sync, std::int64_t now)
{
    std::set<int> taken;
    if (!syncUniverses().count(sync.universe)) return taken; // another receiver's
    const auto known = m_syncs.find(sync.universe);
    if (known != m_syncs.end() && now - known->second.seen < kStaleMs && known->second.cid == sync.cid &&
        sacnLate(sync.sequence, known->second.sequence)) {
        ++m_reordered;
        return taken;
    }
    m_syncs[sync.universe] = {now, sync.cid, sync.sequence};
    for (auto i = m_held.begin(); i != m_held.end();) {
        const Arrival &a = i->second;
        if (a.frame.sync != sync.universe) {
            ++i;
            continue;
        }
        if (now - a.at < kStaleMs) { // older: of a source that went, not levels to go back to
            take(i->first, a, now);
            taken.insert(a.frame.universe);
        }
        i = m_held.erase(i);
    }
    return taken;
}

void Sources::prune(std::int64_t now)
{
    std::erase_if(m_streams, [now](const auto &entry) { return now - entry.second.seen > kForgetMs; });
    std::erase_if(m_held, [now](const auto &entry) { return now - entry.second.at > kForgetMs; });
    if (m_syncs.empty()) return;
    const auto named = syncUniverses();
    std::erase_if(m_syncs, [&named](const auto &entry) { return !named.count(entry.first); });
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
