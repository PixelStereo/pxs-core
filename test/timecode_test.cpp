#include <pxs/core/timecode/clock.h>
#include <pxs/core/timecode/router.h>
#include <pxs/core/timecode/timecode.h>

#include "check.h"

#include <atomic>
#include <chrono>
#include <thread>

using namespace pxs::core::timecode;

static void model()
{
    CHECK_EQ((Timecode{1, 2, 3, 4, TcRate::Fps25}.toString()), std::string("01:02:03:04"));
    CHECK_EQ((Timecode{0, 1, 0, 2, TcRate::Fps2997Df}.toString()), std::string("00:01:00;02"));
    CHECK(!(Timecode{0, 1, 0, 0, TcRate::Fps2997Df}.valid())); // dropped
    CHECK((Timecode{0, 10, 0, 0, TcRate::Fps2997Df}.valid()));
    CHECK(Timecode::parse(" 10:00:00.12 ", TcRate::Fps25).has_value());
    CHECK(!Timecode::parse("10:00:00", TcRate::Fps25));
    CHECK(!Timecode::parse("10:00:00:00:00", TcRate::Fps25));
    CHECK(!Timecode::parse("10:00:00:25", TcRate::Fps25));
    CHECK(!Timecode::parse("a:00:00:00", TcRate::Fps25));
    CHECK(!Timecode::parse("99999999999999999999:0:0:0", TcRate::Fps25));
    for (TcRate r : {TcRate::Fps24, TcRate::Fps25, TcRate::Fps2997Df, TcRate::Fps30}) {
        for (std::int64_t n = 0; n < Timecode::framesPerDay(r); n += 997) {
            const Timecode t = Timecode::fromFrames(n, r);
            CHECK(t.valid());
            CHECK_EQ(t.toFrames(), n);
        }
        CHECK_EQ(Timecode::fromFrames(-1, r).toFrames(), Timecode::framesPerDay(r) - 1);
    }
    CHECK_EQ(Timecode::fromSeconds(1e300, TcRate::Fps25).toFrames(), 0);
}

static void wire()
{
    for (TcRate r : {TcRate::Fps24, TcRate::Fps25, TcRate::Fps2997Df, TcRate::Fps30}) {
        const Timecode from{10, 20, 30, 12, r};
        ltc::Encoder enc(48000);
        std::vector<float> audio;
        for (int i = 0; i < 10; ++i) enc.frame(Timecode::fromFrames(from.toFrames() + i, r), audio);
        ltc::Decoder dec(48000);
        dec.push(audio.data(), audio.size());
        const auto read = dec.take();
        CHECK(read.has_value());
        if (read) CHECK(read->toFrames() >= from.toFrames() + 7 && read->toFrames() <= from.toFrames() + 9);

        mtc::Decoder midi;
        const auto full = mtc::fullFrame(from);
        CHECK(midi.push(full.data(), full.size()));
        CHECK(midi.current() == from);
        bool got = false;
        for (int piece = 0; piece < 8; ++piece) {
            const std::uint8_t msg[2] = {0xF1, mtc::quarterFrame(from, piece)};
            got = midi.push(msg, 2);
        }
        CHECK(got);
        CHECK(midi.current() == Timecode::fromFrames(from.toFrames() + 2, r));
    }
}

static void clocks()
{
    std::int64_t now = 0;
    int samples = 0;
    TcClock c([&] { ++samples; return now; });
    c.generate(TcRate::Fps25, Timecode{1, 0, 0, 0, TcRate::Fps25}, false);
    CHECK(!c.sent());
    CHECK_EQ(c.shown().timecode().toString(), std::string("01:00:00:00"));
    c.generate(TcRate::Fps25, Timecode{1, 0, 0, 0, TcRate::Fps25}, true);
    now += 2000000000;
    CHECK(c.sent().has_value());
    CHECK_EQ(c.shown().timecode().toString(), std::string("01:00:02:00"));
    c.generate(TcRate::Fps25, Timecode{1, 0, 0, 0, TcRate::Fps25}, false); // stopped: held
    now += 1000000000;
    CHECK_EQ(c.shown().timecode().toString(), std::string("01:00:02:00"));
    c.locate();
    CHECK_EQ(c.shown().timecode().toString(), std::string("01:00:00:00"));

    c.follow();
    CHECK(c.following());
    CHECK(!c.sent());
    c.received(Timecode{2, 0, 0, 0, TcRate::Fps30});
    now += 100000000;
    CHECK(c.sent().has_value());
    CHECK_EQ(c.shown().timecode().toString(), std::string("02:00:00:03"));
    samples = 0;
    now += TcClock::kStaleNs - 100000001;
    CHECK(c.shown().running);
    CHECK_EQ(samples, 1);
    CHECK(c.sent().has_value());
    CHECK_EQ(samples, 2);
    ++now;
    CHECK(!c.sent());
    CHECK(!c.shown().running);

    // Its input taken away: a frame still on its way from it (another thread's) does not move the clock made here
    c.generate(TcRate::Fps25, Timecode{1, 0, 0, 0, TcRate::Fps25}, true);
    c.received(Timecode{2, 0, 0, 0, TcRate::Fps30});
    now += 1000000000;
    CHECK_EQ(c.shown().timecode().toString(), std::string("01:00:01:00"));
    CHECK(c.shown().rate == TcRate::Fps25);
}

struct FakeAudio : TimecodeRouter::AudioDevice {
    std::atomic<bool> *stop;
    std::thread thread;
    ltc::Decoder *decoder;
    std::mutex *mutex;
    ~FakeAudio() override
    {
        stop->store(true);
        if (thread.joinable()) thread.join();
    }
    bool openPlayback(const std::string &, Playback cb, std::string *) override
    {
        stop->store(false);
        thread = std::thread([this, cb] {
            std::vector<float> out(480 * 2), right(480);
            while (!stop->load()) {
                std::fill(out.begin(), out.end(), 0.0f);
                cb(out.data(), 480, 2);
                for (std::size_t i = 0; i < right.size(); ++i) right[i] = out[i * 2 + 1];
                {
                    const std::lock_guard<std::mutex> lk(*mutex);
                    decoder->push(right.data(), right.size());
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        });
        return true;
    }
    std::string name() const override { return "fake"; }
    int channels() const override { return 2; }
};

static void router()
{
    std::atomic<bool> stop{false};
    ltc::Decoder decoder(48000);
    std::mutex mutex;
    mtc::Decoder midi;
    std::optional<Timecode> read;
    auto clock = std::make_shared<TcClock>();
    clock->generate(TcRate::Fps25, Timecode{1, 0, 0, 0, TcRate::Fps25}, true);
    {
        TimecodeRouter r(
            [&] {
                auto d = std::make_unique<FakeAudio>();
                d->stop = &stop;
                d->decoder = &decoder;
                d->mutex = &mutex;
                return d;
            },
            48000, {});
        r.setTestSink([&](std::uint64_t output, const std::vector<std::uint8_t> &msg) {
            const std::lock_guard<std::mutex> lk(mutex);
            if (output == 1) midi.push(msg.data(), msg.size());
        });
        TimecodeRouter::Stream s;
        s.output = 7;
        s.read = [clock] { return clock->sent(); };
        s.routes = {tcroute::midi(1), tcroute::audio(2), tcroute::audio(3), "nonsense:4"};
        r.configure({s}, {MidiOutput{1, "Midi", "port"}},
                    {AudioChannelOutput{2, "Right", "card", 1}, AudioChannelOutput{3, "Absent", "card", 5}});
        const auto both = [&] { // each destination was heard
            const std::lock_guard<std::mutex> lk(mutex);
            if (const auto t = decoder.take()) read = t;
            return midi.current().has_value() && read.has_value();
        };
        for (int i = 0; i < 300 && !both(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK_EQ(r.midiStatus(1), std::string("Test"));
        CHECK_EQ(r.audioStatus(2), std::string("Sending LTC"));
        CHECK_EQ(r.audioStatus(3), std::string("Channel 6: fake has 2"));
    }
    const std::lock_guard<std::mutex> lk(mutex);
    CHECK(midi.current().has_value());
    if (const auto at = midi.current()) CHECK_EQ(at->h, 1);
    CHECK(read.has_value());
    if (read) CHECK_EQ(read->h, 1);
}

// A MIDI interface unplugged during a show, then plugged in again
static void replugged()
{
    struct Plug {
        std::atomic<bool> in{true};
        std::atomic<int> opened{0}, sent{0}, lost{0};
        std::atomic<bool> fullFirst{false}; // the first message of the port opened last is a full frame
    } plug;
    struct Cable : TimecodeRouter::MidiPort {
        explicit Cable(Plug &p) : plug(p) {}
        void send(const std::vector<std::uint8_t> &message) override
        {
            if (first) plug.fullFirst = !message.empty() && message[0] == 0xF0;
            first = false;
            ++(alive && plug.in ? plug.sent : plug.lost);
        }
        bool connected() override { return alive = alive && plug.in; } // plugged in again, this one stays dead
        Plug &plug;
        bool first = true, alive = true;
    };
    const auto until = [](const std::function<bool()> &done) {
        for (int i = 0; i < 400 && !done(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return done();
    };
    auto clock = std::make_shared<TcClock>();
    clock->generate(TcRate::Fps25, Timecode{1, 0, 0, 0, TcRate::Fps25}, true);
    TimecodeRouter r({}, 48000, [&](const MidiOutput &, std::string *error) -> std::shared_ptr<TimecodeRouter::MidiPort> {
        if (!plug.in) {
            *error = "not found";
            return nullptr;
        }
        ++plug.opened;
        return std::make_shared<Cable>(plug);
    });
    TimecodeRouter::Stream s;
    s.output = 7;
    s.read = [clock] { return clock->sent(); };
    s.routes = {tcroute::midi(1)};
    r.configure({s}, {MidiOutput{1, "Midi", "port"}}, {});
    CHECK(until([&] { return plug.sent > 0 && r.midiStatus(1) == "Sending MTC"; }));
    plug.in = false;
    CHECK(until([&] { return r.midiStatus(1) == "not found"; }));
    plug.sent = 0;
    plug.fullFirst = false;
    plug.in = true;
    CHECK(until([&] { return plug.sent > 0 && r.midiStatus(1) == "Sending MTC"; }));
    CHECK_EQ(plug.opened.load(), 2);
    CHECK(plug.fullFirst);

    // The same of a sound card
    struct Card : TimecodeRouter::AudioDevice {
        explicit Card(Plug &p) : plug(p) {}
        bool openPlayback(const std::string &, Playback, std::string *error) override
        {
            if (!plug.in) *error = "no card";
            else ++plug.opened;
            return plug.in;
        }
        std::string name() const override { return "card"; }
        int channels() const override { return 2; }
        bool connected() override { return plug.in; }
        Plug &plug;
    };
    Plug card;
    TimecodeRouter sound([&card] { return std::make_unique<Card>(card); }, 48000, {});
    s.routes = {tcroute::audio(2)};
    sound.configure({s}, {}, {AudioChannelOutput{2, "Ltc", "card", 0}});
    CHECK(until([&] { return sound.audioStatus(2) == "Sending LTC"; }));
    card.in = false;
    CHECK(until([&] { return sound.audioStatus(2) == "no card"; }));
    card.in = true;
    CHECK(until([&] { return sound.audioStatus(2) == "Sending LTC"; }));
    CHECK_EQ(card.opened.load(), 2);
}

static void routes()
{
    CHECK_EQ(tcroute::id("midi:18446744073709551615"), UINT64_MAX);
    CHECK_EQ(tcroute::id("midi:18446744073709551616"), 0u);
    CHECK(tcroute::kind("midi:x") == tcroute::Kind::None);
    std::set<std::string> taken;
    std::vector<std::string> a = {"midi:1", "midi:01", "audio:2", "midi:1"};
    tcroute::claim(a, taken, [](const std::string &) { return true; });
    CHECK_EQ(a.size(), 2u);
}

// Whatever comes from a port or a sound card
static void hostile()
{
    mtc::Decoder midi;
    ltc::Decoder audio(48000);
    unsigned seed = 7;
    const auto random = [&seed] {
        seed = seed * 1103515245u + 12345u;
        return seed >> 8;
    };
    for (int i = 0; i < 20000; ++i) {
        std::vector<std::uint8_t> msg(random() % 14);
        for (auto &b : msg) b = std::uint8_t(random());
        if (msg.size() > 4 && i % 2) {
            msg[0] = 0xF0;
            msg[1] = 0x7F;
            msg[3] = msg[4] = 0x01;
        }
        midi.push(msg.data(), msg.size());
        if (const auto now = midi.current()) CHECK(now->valid() || now->f < Timecode::nominalFps(now->rate));
        float samples[64];
        for (float &s : samples) s = (random() % 7) ? ((random() & 1) ? 0.5f : -0.5f) : 0.0f;
        audio.push(samples, 64);
        if (const auto read = audio.take()) CHECK(read->valid());
    }
    // The noise over, the signal that follows is read: what was measured on the noise does not stick
    for (const auto rate : {TcRate::Fps24, TcRate::Fps25, TcRate::Fps30}) {
        for (const int sampleRate : {44100, 48000, 96000}) {
            ltc::Decoder decoder(sampleRate);
            std::vector<float> samples(20000);
            for (float &s : samples) s = (random() & 1) ? 0.5f : -0.5f;
            decoder.push(samples.data(), samples.size());
            ltc::Encoder encoder(sampleRate);
            samples.clear();
            for (int f = 0; f < 20; ++f) encoder.frame(Timecode{1, 2, 3, f, rate}, samples);
            decoder.take();
            decoder.push(samples.data(), samples.size());
            const auto read = decoder.take();
            CHECK(read && read->h == 1 && read->m == 2 && read->s == 3 && read->f >= 10 && read->rate == rate);
        }
    }
}

// ArtTimeCode: every rate there and back, and what is not one
void artNet()
{
    const Timecode at{1, 2, 3, 4, TcRate::Fps25};
    const auto packet = artnet::encode({at, 5});
    CHECK((packet == std::vector<std::uint8_t>{'A', 'r', 't', '-', 'N', 'e', 't', 0, 0x00, 0x97, 0, 14, 0, 5, 4, 3, 2, 1, 1}));
    for (int rate = 0; rate < 4; ++rate) {
        const Timecode last{23, 59, 59, Timecode::nominalFps(TcRate(rate)) - 1, TcRate(rate)};
        const auto sent = artnet::encode({last, 0});
        const auto read = artnet::decode(sent.data(), sent.size());
        CHECK(read && read->timecode == last && read->stream == 0);
    }
    CHECK(artnet::encode({{24, 0, 0, 0, TcRate::Fps25}, 0}).empty());
    CHECK(artnet::encode({at, 256}).empty() && artnet::encode({at, -1}).empty());
    CHECK(!artnet::decode(nullptr, 19));
    for (std::size_t n = 0; n < packet.size(); ++n) CHECK(!artnet::decode(packet.data(), n));
    const auto wrong = [&packet](std::size_t byte, std::uint8_t value) {
        auto p = packet;
        p[byte] = value;
        return !artnet::decode(p.data(), p.size());
    };
    CHECK(wrong(0, 'a') && wrong(9, 0x50) && wrong(11, 13) && wrong(18, 4));
    CHECK(wrong(14, 25) && wrong(15, 60) && wrong(16, 60) && wrong(17, 24));
    auto padded = packet;
    padded.push_back(0);
    CHECK(artnet::decode(padded.data(), padded.size()));
}

int main()
{
    artNet();
    hostile();
    model();
    wire();
    clocks();
    router();
    replugged();
    routes();
    return pxs_test::finish("timecode");
}
