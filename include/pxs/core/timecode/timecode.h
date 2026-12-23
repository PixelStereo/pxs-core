#pragma once
// SMPTE timecode: hours, minutes, seconds and frames at a rate (24, 25, 29.97 drop frame, 30), and how it travels:
//  - LTC (linear timecode): 80-bit frames in a biphase-mark audio signal (SMPTE 12M);
//  - MTC (MIDI timecode): quarter-frame messages, 8 for a whole timecode over two frames, and full-frame SysEx;
//  - Art-Net's ArtTimeCode: a datagram for each frame, from a console or a player to the network;
//  - ATC (ancillary timecode): carried by the video itself (SDI, or NDI's frames), read where it comes in.
// Pure functions and small state machines: no I/O (clock.h keeps the time, router.h sends it).
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::core::timecode {

enum class TcRate { Fps24 = 0, Fps25 = 1, Fps2997Df = 2, Fps30 = 3 }; // the MTC rate codes

struct Timecode {
    int h = 0, m = 0, s = 0, f = 0;
    TcRate rate = TcRate::Fps25;

    static int nominalFps(TcRate r) { return r == TcRate::Fps24 ? 24 : r == TcRate::Fps25 ? 25 : 30; }
    static double realFps(TcRate r) { return r == TcRate::Fps2997Df ? 30000.0 / 1001.0 : double(nominalFps(r)); }
    static bool dropFrame(TcRate r) { return r == TcRate::Fps2997Df; }
    static std::string rateName(TcRate r); // "25 fps", "29.97 fps drop frame"…
    static constexpr std::int64_t kDayFrames30 = 24LL * 3600 * 30;
    static std::int64_t framesPerDay(TcRate r);

    bool valid() const;
    std::int64_t toFrames() const;                          // frames since 00:00:00:00 (drop frame: the numbers skipped)
    static Timecode fromFrames(std::int64_t n, TcRate r);   // wraps every 24 hours, negative from the end
    double toSeconds() const { return double(toFrames()) / realFps(rate); }
    static Timecode fromSeconds(double s, TcRate r);        // the frame being shown at `s`
    std::string toString() const;                           // "HH:MM:SS:FF" (";" before the frames in drop frame)
    static std::optional<Timecode> parse(std::string_view s, TcRate r); // "HH:MM:SS:FF" or ";" or "."

    bool operator==(const Timecode &o) const { return h == o.h && m == o.m && s == o.s && f == o.f && rate == o.rate; }
    bool operator!=(const Timecode &o) const { return !(*this == o); }
};

// Successive frames of a running clock, for a transmitter that sends one every frame of its own: each follows the last one by
// `step` frames, and goes back to the clock only when it is more than 2 frames away (a seek, a loop, a drift). So that the frame
// sent never repeats or skips because of the jitter between the clock and the transmitter.
class TcSequence {
public:
    std::optional<Timecode> next(const std::optional<Timecode> &clock, int step = 1);
    bool jumped() const { return m_jumped; } // the last next() went back to the clock (not on its first)
    void reset() { m_last.reset(); }

private:
    std::optional<Timecode> m_last;
    bool m_jumped = false;
};

// What a clock shows right now, in frames (a fraction: how far into the current frame it is)
struct TcReading {
    double frames = 0;
    TcRate rate = TcRate::Fps25;
    bool running = false; // advancing (else held: a pause, a source that stopped coming)
    bool forward = true;
    Timecode timecode() const;
};

namespace ltc {

// Renders LTC to audio from a clock: while it runs forwards, one frame after the other (resynchronised on a jump); while it is
// held or runs backwards, the frame shown again and again. No clock: silence.
class Generator;

std::array<std::uint8_t, 80> encodeFrame(const Timecode &tc); // one bit per byte (0 or 1), bit 0 sent first
std::optional<Timecode> decodeFrame(const std::array<std::uint8_t, 80> &bits, TcRate nonDropRate);

// Biphase-mark audio of successive frames (the polarity is kept from one frame to the next)
class Encoder {
public:
    explicit Encoder(int sampleRate, float amplitude = 0.5f) : m_rate(sampleRate), m_amp(amplitude) {}
    void frame(const Timecode &tc, std::vector<float> &out); // appends one frame

private:
    int m_rate;
    float m_amp, m_level = 1;
    double m_phase = 0; // fraction of a sample owed to the next half bit
};

// Reads LTC from audio: any sample rate, any frame rate (told from the bit period), either polarity.
class Decoder {
public:
    explicit Decoder(int sampleRate);
    void push(const float *samples, std::size_t n);
    std::optional<Timecode> take(); // the last whole frame read since the previous call (the frame it names)
    double fps() const;             // the frame rate measured

private:
    void edge(double length);
    void bit(std::uint8_t b);
    int m_rate;
    bool m_high = false;
    double m_count = 0;   // samples since the last transition
    double m_period;      // samples per bit, adapted
    bool m_half = false;  // the first half of a 1 was seen
    std::array<std::uint8_t, 80> m_bits{};
    int m_have = 0;
    std::optional<Timecode> m_last;
};

class Generator {
public:
    explicit Generator(int sampleRate) : m_rate(sampleRate), m_enc(sampleRate) {}
    // Fills `frames` samples; the same value in every channel
    void render(float *out, int frames, int channels, const std::function<std::optional<TcReading>()> &clock);

private:
    int m_rate;
    Encoder m_enc;
    std::vector<float> m_buf;
    std::size_t m_pos = 0;
    TcSequence m_seq;
};

} // namespace ltc

namespace mtc {

// The data byte of quarter-frame piece 0..7 of `tc` (the message is F1 <byte>)
std::uint8_t quarterFrame(const Timecode &tc, int piece);
// F0 7F 7F 01 01 hh mm ss ff F7
std::vector<std::uint8_t> fullFrame(const Timecode &tc);

// Reads MTC messages (quarter frames and full frames); `current` is the timecode to show now (2 frames added when it comes from
// the quarter frames, which describe the frame their sequence started at)
class Decoder {
public:
    bool push(const std::uint8_t *msg, std::size_t len); // true: `current` changed
    std::optional<Timecode> current() const { return m_current; }

private:
    std::array<int, 8> m_pieces{};
    int m_received = 0; // bits of the pieces seen since piece 0
    std::optional<Timecode> m_current;
};

} // namespace mtc

namespace artnet {

// ArtTimeCode (Art-Net 4, OpTimeCode), on the port of Art-Net's DMX
struct Packet {
    Timecode timecode;
    int stream = 0; // 0: the master, the one to follow; 1..255: others beside it
};
std::vector<std::uint8_t> encode(const Packet &packet);                      // empty: not a timecode, or not a stream
std::optional<Packet> decode(const std::uint8_t *data, std::size_t size); // nothing: another packet, or a time that is none

} // namespace artnet

// MTC from a clock's readings, called often (each millisecond or so). While the clock runs forwards: quarter frames, four
// per frame, each sequence of eight starting on an even frame and carrying its timecode; when it starts, jumps or changes
// rate: a full frame first. Held still or running backwards: a full frame each time the frame shown changes (receivers
// locate on it). Pure: no I/O, no clock of its own.
class MtcSender {
public:
    using Message = std::vector<std::uint8_t>;
    // The messages due since the last call (none: the clock shows nothing, nothing is sent)
    void step(const std::optional<TcReading> &r, std::vector<Message> &out);

private:
    bool m_quarter = false;       // sending quarter frames
    std::int64_t m_nextQ = 0;     // the next quarter frame to send (frame × 4 + its quarter)
    TcRate m_rate = TcRate::Fps25;
    std::int64_t m_held = -1;     // the frame last sent as a full frame while held (-1: none)
};

} // namespace pxs::core::timecode
