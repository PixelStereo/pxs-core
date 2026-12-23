#include <pxs/core/timecode/timecode.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace pxs::core::timecode {

std::string Timecode::rateName(TcRate r)
{
    switch (r) {
    case TcRate::Fps24: return "24 fps";
    case TcRate::Fps25: return "25 fps";
    case TcRate::Fps2997Df: return "29.97 fps drop frame";
    case TcRate::Fps30: return "30 fps";
    }
    return {};
}

bool Timecode::valid() const
{
    if (h < 0 || h > 23 || m < 0 || m > 59 || s < 0 || s > 59 || f < 0 || f >= nominalFps(rate)) return false;
    // Drop frame: frames 0 and 1 do not exist at the start of each minute but every tenth
    return !(dropFrame(rate) && s == 0 && f < 2 && m % 10 != 0);
}

std::int64_t Timecode::framesPerDay(TcRate r)
{
    if (r == TcRate::Fps2997Df) return 24LL * 6 * 17982; // 17982 frames each ten minutes
    return 24LL * 3600 * nominalFps(r);
}

std::int64_t Timecode::toFrames() const
{
    const int fps = nominalFps(rate);
    std::int64_t n = (std::int64_t(h) * 3600 + std::int64_t(m) * 60 + s) * fps + f;
    if (dropFrame(rate)) {
        const std::int64_t minutes = std::int64_t(h) * 60 + m;
        n -= 2 * (minutes - minutes / 10);
    }
    return n;
}

Timecode Timecode::fromFrames(std::int64_t n, TcRate r)
{
    const std::int64_t day = framesPerDay(r);
    n %= day;
    if (n < 0) n += day;
    if (dropFrame(r)) { // back to the numbers shown: the two skipped each minute but every tenth added
        const std::int64_t tens = n / 17982, rest = n % 17982;
        n += 18 * tens + (rest > 1 ? 2 * ((rest - 2) / 1798) : 0);
    }
    const int fps = nominalFps(r);
    Timecode t;
    t.rate = r;
    t.f = int(n % fps);
    t.s = int((n / fps) % 60);
    t.m = int((n / (std::int64_t(fps) * 60)) % 60);
    t.h = int((n / (std::int64_t(fps) * 3600)) % 24);
    return t;
}

Timecode Timecode::fromSeconds(double s, TcRate r)
{
    const double n = std::floor(s * realFps(r) + 1e-6);
    // A time no day holds (or not a number) is 0: the conversion to an integer must be defined
    return fromFrames(std::isfinite(n) && std::fabs(n) < 9.0e18 ? std::int64_t(n) : 0, r);
}

std::string Timecode::toString() const
{
    char out[64];
    std::snprintf(out, sizeof out, "%02d:%02d:%02d%c%02d", h, m, s, dropFrame(rate) ? ';' : ':', f);
    return out;
}

namespace {
bool isSpace(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

bool parseNumber(std::string_view s, int &out)
{
    while (!s.empty() && isSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && isSpace(s.back())) s.remove_suffix(1);
    bool negative = false;
    if (!s.empty() && (s.front() == '+' || s.front() == '-')) {
        negative = s.front() == '-';
        s.remove_prefix(1);
    }
    if (s.empty()) return false;
    long long v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
        if (v > 1000000) return false;
    }
    out = int(negative ? -v : v);
    return true;
}
} // namespace

std::optional<Timecode> Timecode::parse(std::string_view text, TcRate r)
{
    int v[4] = {0, 0, 0, 0};
    std::size_t from = 0;
    for (int i = 0; i < 4; ++i) {
        const std::size_t at = text.find_first_of(":;.", from);
        if ((i < 3) != (at != std::string_view::npos)) return std::nullopt; // four parts, no more
        if (!parseNumber(text.substr(from, at == std::string_view::npos ? text.size() - from : at - from), v[i])) return std::nullopt;
        from = at + 1;
    }
    const Timecode t{v[0], v[1], v[2], v[3], r};
    if (!t.valid()) return std::nullopt;
    return t;
}

std::optional<Timecode> TcSequence::next(const std::optional<Timecode> &clock, int step)
{
    m_jumped = false;
    if (!clock) {
        m_last.reset();
        return std::nullopt;
    }
    if (m_last && m_last->rate == clock->rate) {
        const Timecode on = Timecode::fromFrames(m_last->toFrames() + step, m_last->rate);
        // Within a frame or two of the clock (its reading and this one's ticks are not in step): it goes on
        std::int64_t d = clock->toFrames() - on.toFrames();
        const std::int64_t day = Timecode::framesPerDay(clock->rate);
        if (d > day / 2) d -= day;
        if (d < -day / 2) d += day;
        if (d >= -2 && d <= 2) {
            m_last = on;
            return on;
        }
    }
    m_jumped = bool(m_last);
    m_last = clock;
    return clock;
}

Timecode TcReading::timecode() const
{
    const double n = std::floor(frames + 1e-6);
    return Timecode::fromFrames(std::isfinite(n) && std::fabs(n) < 9.0e18 ? std::int64_t(n) : 0, rate);
}

// ---------------------------------------------------------------------------
// LTC
// ---------------------------------------------------------------------------
namespace ltc {

void Generator::render(float *out, int frames, int channels, const std::function<std::optional<TcReading>()> &clock)
{
    for (int i = 0; i < frames; ++i) {
        if (m_pos >= m_buf.size()) { // the next frame's samples
            m_buf.clear();
            m_pos = 0;
            const std::optional<TcReading> r = clock();
            std::optional<Timecode> tc;
            if (r && r->running && r->forward) {
                tc = m_seq.next(r->timecode());
            } else {
                m_seq.reset();
                if (r) tc = r->timecode();
            }
            if (tc) m_enc.frame(*tc, m_buf);
            if (m_buf.empty()) m_buf.assign(std::size_t(std::max(1, m_rate / 25)), 0.0f); // silence, a 25th of a second at a time
        }
        const float v = m_buf[m_pos++];
        for (int c = 0; c < channels; ++c) out[std::size_t(i) * std::size_t(channels) + std::size_t(c)] = v;
    }
}

namespace {
const std::uint8_t kSync[16] = {0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1}; // bits 64 to 79

void put(std::array<std::uint8_t, 80> &b, int at, int bits, int v)
{
    for (int i = 0; i < bits; ++i) b[std::size_t(at) + std::size_t(i)] = std::uint8_t((v >> i) & 1);
}

int get(const std::array<std::uint8_t, 80> &b, int at, int bits)
{
    int v = 0;
    for (int i = 0; i < bits; ++i) v |= b[std::size_t(at) + std::size_t(i)] << i;
    return v;
}
} // namespace

std::array<std::uint8_t, 80> encodeFrame(const Timecode &tc)
{
    std::array<std::uint8_t, 80> b{};
    put(b, 0, 4, tc.f % 10);
    put(b, 8, 2, tc.f / 10);
    b[10] = Timecode::dropFrame(tc.rate) ? 1 : 0;
    put(b, 16, 4, tc.s % 10);
    put(b, 24, 3, tc.s / 10);
    put(b, 32, 4, tc.m % 10);
    put(b, 40, 3, tc.m / 10);
    put(b, 48, 4, tc.h % 10);
    put(b, 56, 2, tc.h / 10);
    std::copy(kSync, kSync + 16, b.begin() + 64);
    // The polarity correction bit (59 at 25 fps, 27 at the others) keeps an even number of 0s in the frame
    const std::size_t correction = tc.rate == TcRate::Fps25 ? 59 : 27;
    int zeros = 0;
    for (std::uint8_t bit : b) zeros += !bit;
    if (zeros % 2) b[correction] = 1;
    return b;
}

std::optional<Timecode> decodeFrame(const std::array<std::uint8_t, 80> &b, TcRate nonDropRate)
{
    if (!std::equal(kSync, kSync + 16, b.begin() + 64)) return std::nullopt;
    Timecode t;
    t.rate = b[10] ? TcRate::Fps2997Df : (nonDropRate == TcRate::Fps2997Df ? TcRate::Fps30 : nonDropRate);
    t.f = get(b, 0, 4) + 10 * get(b, 8, 2);
    t.s = get(b, 16, 4) + 10 * get(b, 24, 3);
    t.m = get(b, 32, 4) + 10 * get(b, 40, 3);
    t.h = get(b, 48, 4) + 10 * get(b, 56, 2);
    if (get(b, 0, 4) > 9 || get(b, 16, 4) > 9 || get(b, 32, 4) > 9 || get(b, 48, 4) > 9 || !t.valid()) return std::nullopt;
    return t;
}

void Encoder::frame(const Timecode &tc, std::vector<float> &out)
{
    const std::array<std::uint8_t, 80> bits = encodeFrame(tc);
    const double half = double(m_rate) / (Timecode::realFps(tc.rate) * 160.0); // samples per half bit
    for (std::uint8_t bit : bits)
        for (int k = 0; k < 2; ++k) {
            if (k == 0 || bit) m_level = -m_level; // a transition at the start of each bit, and in the middle of a 1
            const double end = m_phase + half;
            const int n = int(std::floor(end)) - int(std::floor(m_phase));
            for (int i = 0; i < n; ++i) out.push_back(m_level * m_amp);
            m_phase = end - std::floor(end);
        }
}

Decoder::Decoder(int sampleRate) : m_rate(sampleRate), m_period(double(sampleRate) / (25.0 * 80.0)) {}

double Decoder::fps() const { return double(m_rate) / (80.0 * m_period); }

void Decoder::push(const float *samples, std::size_t n)
{
    for (std::size_t i = 0; i < n; ++i) {
        const float x = samples[i];
        m_count += 1;
        const bool high = m_high ? x > -0.01f : x > 0.01f; // a little hysteresis against noise around zero
        if (high != m_high) {
            edge(m_count);
            m_count = 0;
            m_high = high;
        }
    }
}

void Decoder::edge(double length)
{
    if (length < 0.75 * m_period) { // half a bit
        m_period += 0.02 * (2 * length - m_period);
        if (m_half) {
            m_half = false;
            bit(1);
        } else {
            m_half = true;
        }
        return;
    }
    if (length > 1.6 * m_period) { // a gap (silence, a cut): the frame starts again
        // No longer than a bit of the slowest rate: the period may be the wrong one (measured on noise), so it follows
        if (length < 1.2 * m_rate / (23.0 * 80.0)) m_period += 0.02 * (length - m_period);
        m_half = false;
        m_have = 0;
        return;
    }
    m_period += 0.02 * (length - m_period);
    m_half = false;
    bit(0);
}

void Decoder::bit(std::uint8_t b)
{
    if (m_have < 80) {
        m_bits[std::size_t(m_have++)] = b;
    } else {
        std::rotate(m_bits.begin(), m_bits.begin() + 1, m_bits.end());
        m_bits[79] = b;
    }
    if (m_have < 80) return;
    // Its rate: told by the drop-frame flag, else measured
    const double f = fps();
    const TcRate hint = f < 24.5 ? TcRate::Fps24 : f < 27.5 ? TcRate::Fps25 : TcRate::Fps30;
    if (auto t = decodeFrame(m_bits, hint)) {
        m_last = t;
        m_have = 0;
    }
}

std::optional<Timecode> Decoder::take()
{
    std::optional<Timecode> t = m_last;
    m_last.reset();
    return t;
}

} // namespace ltc

// ---------------------------------------------------------------------------
// MTC
// ---------------------------------------------------------------------------
namespace mtc {

std::uint8_t quarterFrame(const Timecode &tc, int piece)
{
    int v = 0;
    switch (piece & 7) {
    case 0: v = tc.f & 0x0F; break;
    case 1: v = (tc.f >> 4) & 0x01; break;
    case 2: v = tc.s & 0x0F; break;
    case 3: v = (tc.s >> 4) & 0x03; break;
    case 4: v = tc.m & 0x0F; break;
    case 5: v = (tc.m >> 4) & 0x03; break;
    case 6: v = tc.h & 0x0F; break;
    case 7: v = ((tc.h >> 4) & 0x01) | (int(tc.rate) << 1); break;
    default: break; // (piece & 7) is 0..7
    }
    return std::uint8_t(((piece & 7) << 4) | v);
}

std::vector<std::uint8_t> fullFrame(const Timecode &tc)
{
    return {0xF0, 0x7F, 0x7F, 0x01, 0x01, std::uint8_t((int(tc.rate) << 5) | (tc.h & 0x1F)), std::uint8_t(tc.m),
            std::uint8_t(tc.s), std::uint8_t(tc.f), 0xF7};
}

bool Decoder::push(const std::uint8_t *msg, std::size_t len)
{
    if (len >= 2 && msg[0] == 0xF1) {
        const int piece = (msg[1] >> 4) & 7, nibble = msg[1] & 0x0F;
        m_pieces[std::size_t(piece)] = nibble;
        m_received = piece == 0 ? 1 : m_received | (1 << piece);
        if (piece != 7 || m_received != 0xFF) return false;
        Timecode t;
        t.rate = TcRate((m_pieces[7] >> 1) & 3);
        t.f = m_pieces[0] | ((m_pieces[1] & 1) << 4);
        t.s = m_pieces[2] | ((m_pieces[3] & 3) << 4);
        t.m = m_pieces[4] | ((m_pieces[5] & 3) << 4);
        t.h = m_pieces[6] | ((m_pieces[7] & 1) << 4);
        if (!t.valid()) return false;
        // The eight pieces take two frames to come: the timecode they hold is two frames old by now
        m_current = Timecode::fromFrames(t.toFrames() + 2, t.rate);
        return true;
    }
    if (len >= 10 && msg[0] == 0xF0 && msg[1] == 0x7F && msg[3] == 0x01 && msg[4] == 0x01) { // full frame
        Timecode t;
        t.rate = TcRate((msg[5] >> 5) & 3);
        t.h = msg[5] & 0x1F;
        t.m = msg[6];
        t.s = msg[7];
        t.f = msg[8];
        if (!t.valid()) return false;
        m_current = t;
        m_received = 0;
        return true;
    }
    return false;
}

} // namespace mtc

namespace artnet {

namespace {
constexpr std::uint8_t kHead[] = {'A', 'r', 't', '-', 'N', 'e', 't', 0, 0x00, 0x97}; // the opcode, low byte first
constexpr int kProtocol = 14;
constexpr std::size_t kSize = 19;
} // namespace

std::vector<std::uint8_t> encode(const Packet &p)
{
    const Timecode &t = p.timecode;
    if (!t.valid() || p.stream < 0 || p.stream > 255) return {};
    std::vector<std::uint8_t> d(std::begin(kHead), std::end(kHead));
    for (const int field : {0, kProtocol, 0, p.stream, t.f, t.s, t.m, t.h, int(t.rate)}) d.push_back(std::uint8_t(field));
    return d;
}

std::optional<Packet> decode(const std::uint8_t *d, std::size_t size)
{
    if (!d || size < kSize || !std::equal(std::begin(kHead), std::end(kHead), d) || (d[10] << 8 | d[11]) < kProtocol || d[18] > 3)
        return {};
    Packet p{{d[17], d[16], d[15], d[14], TcRate(d[18])}, d[13]}; // its types are MTC's rate codes
    if (!p.timecode.valid()) return {};
    return p;
}

} // namespace artnet

void MtcSender::step(const std::optional<TcReading> &r, std::vector<Message> &out)
{
    if (!r) { // nothing shown: silence, and a full frame first when it comes back
        m_quarter = false;
        m_held = -1;
        return;
    }
    const bool rateChanged = r->rate != m_rate;
    m_rate = r->rate;
    const std::int64_t frame = std::int64_t(std::floor(r->frames + 1e-6));
    const std::int64_t q = std::int64_t(std::floor(r->frames * 4 + 1e-6));
    auto full = [&](std::int64_t f) { out.push_back(mtc::fullFrame(Timecode::fromFrames(f, m_rate))); };
    if (r->running && r->forward) {
        // Starts, or jumps (a seek, a loop back, midnight, a source that skipped): receivers locate on a full frame
        if (!m_quarter || rateChanged || q < m_nextQ - 1 || q > m_nextQ + 8) {
            full(frame);
            m_quarter = true;
            m_held = -1;
            m_nextQ = q + 1; // the pieces of a sequence already begun are dropped by receivers: the next one is whole
            return;
        }
        for (; m_nextQ <= q; ++m_nextQ) {
            const Timecode seq = Timecode::fromFrames((m_nextQ >> 3) * 2, m_rate); // the frame its piece 0 starts
            out.push_back({0xF1, mtc::quarterFrame(seq, int(m_nextQ & 7))});
        }
        return;
    }
    if (m_quarter || rateChanged || frame != m_held) { // held, or backwards: where it is now
        full(frame);
        m_held = frame;
    }
    m_quarter = false;
}

} // namespace pxs::core::timecode
