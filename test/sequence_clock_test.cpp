// The show's musical clock and the timing histogram: positions read at a given time (no sleeping), taps, an external sync, the JSON.
#include <pxs/core/feed/change_feed.h>
#include <pxs/core/sequence/beat_clock.h>
#include <pxs/core/sequence/timing_histogram.h>

#include "check.h"

#include <cmath>
#include <limits>
#include <string>
#include <vector>

using namespace pxs::core;
using sequence::BeatClock;
using sequence::TimingHistogram;

namespace {

constexpr std::int64_t kSecond = 1'000'000'000;

struct Heard : ChangeFeed::Observer {
    std::vector<std::string> addresses;
    void parameterWritten(std::uint64_t, std::string_view) override {}
    void layerChanged(std::uint64_t) override {}
    void addressChanged(std::string_view a) override { addresses.emplace_back(a); }
};

void position()
{
    BeatClock c;
    CHECK(!c.running());
    CHECK(c.beatAt(5 * kSecond) == 0); // stopped: where it was
    c.setBpm(120);
    c.start();
    CHECK(c.running());
    const std::int64_t t0 = BeatClock::nowNs();
    // 120 BPM: two beats a second, whatever the moment it is asked at
    CHECK(std::abs(c.beatAt(t0 + kSecond) - c.beatAt(t0) - 2.0) < 1e-9);
    CHECK(std::abs(c.beatAt(t0 + 3 * kSecond) - c.beatAt(t0) - 6.0) < 1e-9);
    c.stop();
    const double held = c.beat();
    CHECK(c.beatAt(BeatClock::nowNs() + 10 * kSecond) == held); // the position is kept
    c.resume();
    CHECK(c.running());
}

void tempoAndBar()
{
    BeatClock c;
    c.setBpm(1000);
    CHECK(c.bpm() == BeatClock::kMaxBpm);
    c.setBpm(1);
    CHECK(c.bpm() == BeatClock::kMinBpm);
    c.setBpm(std::numeric_limits<double>::quiet_NaN());
    CHECK(c.bpm() == BeatClock::kMinBpm); // not a number: unchanged
    c.setBeatsPerBar(0);
    CHECK(c.beatsPerBar() == 1);
    c.setBeatsPerBar(99);
    CHECK(c.beatsPerBar() == 16);
    CHECK(std::abs(c.secondsPerBeat() - 60.0 / BeatClock::kMinBpm) < 1e-12);
}

void taps()
{
    BeatClock c;
    c.setBpm(60);
    BeatClock bounced;
    bounced.tapAt(kSecond);
    bounced.tapAt(kSecond + 50000000);
    bounced.tapAt(kSecond + kSecond / 2);
    CHECK(std::abs(bounced.bpm() - 120.0) < 1e-6);
    CHECK(bounced.timing(1).wait == 0 && bounced.timing(1).secondsPerBeat == 0.5);
    // Four taps half a second apart: 120 BPM
    const std::int64_t t = 100 * kSecond;
    for (int i = 0; i < 4; ++i) c.tapAt(t + i * kSecond / 2);
    CHECK(std::abs(c.bpm() - 120.0) < 1e-6);
    // A pause of more than two seconds starts a new count: the tempo stays until two taps are in
    c.tapAt(t + 10 * kSecond);
    CHECK(std::abs(c.bpm() - 120.0) < 1e-6);
    c.tapAt(t + 10 * kSecond + kSecond); // one second apart: 60 BPM
    CHECK(std::abs(c.bpm() - 60.0) < 1e-6);
}

void quantize()
{
    BeatClock c;
    CHECK(c.secondsToNextAt(1, BeatClock::nowNs()) == 0); // stopped: never
    c.setBpm(120);
    c.start();
    const std::int64_t t0 = BeatClock::nowNs();
    CHECK(c.secondsToNextAt(0, t0) == 0);  // no grid
    CHECK(c.secondsToNextAt(-1, t0) == 0);
    // Started at beat 0 at about t0: a quarter second later is half a beat in, so the next beat is a quarter second away
    const double toBeat = c.secondsToNextAt(1, t0 + kSecond / 4);
    CHECK(toBeat > 0.2 && toBeat < 0.3);
    const double toBar = c.secondsToNextAt(4, t0 + kSecond / 4);
    CHECK(toBar > 1.7 && toBar < 1.8); // the bar: beat 4 from beat 0.5 is three and a half beats, 1.75 s
}

void external()
{
    BeatClock c;
    CHECK(c.source() == BeatClock::Source::Internal);
    c.sync(8.0, 90.0, true);
    CHECK(c.source() == BeatClock::Source::External);
    CHECK(c.bpm() == 90.0);
    CHECK(c.running());
    CHECK(std::abs(c.beatAt(BeatClock::nowNs()) - 8.0) < 0.01);
    c.sync(std::numeric_limits<double>::infinity(), 90.0, false); // not finite: ignored
    CHECK(c.running());
    CHECK(c.bpm() == 90.0);
}

void json()
{
    BeatClock c;
    c.setBpm(133);
    c.setBeatsPerBar(7);
    const std::string doc = c.toJson();
    BeatClock d;
    d.start();
    d.fromJson(doc);
    CHECK(d.bpm() == 133.0);
    CHECK(d.beatsPerBar() == 7);
    CHECK(!d.running()); // a project opens stopped
    d.fromJson("not json");
    CHECK(d.bpm() == 120.0 && d.beatsPerBar() == 4);
    d.fromJson(R"({"bpm": "fast", "beats_per_bar": 3.5})");
    CHECK(d.bpm() == 120.0 && d.beatsPerBar() == 4); // a member of the wrong type: its default
    d.fromJson(R"({"bpm": 9999, "beats_per_bar": 99})");
    CHECK(d.bpm() == BeatClock::kMaxBpm && d.beatsPerBar() == 16);
}

void feed()
{
    ChangeFeed feed;
    Heard heard;
    feed.observe(&heard);
    BeatClock c(&feed);
    c.setBpm(100);
    c.setBeatsPerBar(3);
    c.start();
    c.stop();
    c.resume();
    c.sync(0, 100, true);
    c.fromJson("{}");
    CHECK(heard.addresses.size() >= 6);
    for (const auto &a : heard.addresses) CHECK(a == "/clock");
    feed.ignore(&heard);
}

void histogram()
{
    TimingHistogram h;
    CHECK(h.percentile(0.5) == 0 && h.mean() == 0);
    h.add(std::numeric_limits<double>::quiet_NaN()); // ignored
    CHECK(h.count == 0);
    for (int i = 0; i < 99; ++i) h.add(1.0);
    h.add(40.0);
    CHECK(h.count == 100);
    CHECK(h.max == 40.0);
    CHECK(h.percentile(0.5) == 1.0);   // the upper edge of its bucket, never above max
    CHECK(h.percentile(0.99) == 1.0);  // 99 of 100 are within 1 ms
    CHECK(h.percentile(1.0) == 40.0);
    h.add(-5.0); // below 0: 0
    CHECK(h.count == 101 && h.buckets[0] == 1);
    h.add(1e9); // beyond the last edge: the last bucket, and the percentile is the max
    CHECK(h.buckets[TimingHistogram::kBuckets - 1] == 1);
    CHECK(h.percentile(1.0) == 1e9);
    CHECK(std::isinf(TimingHistogram::edge(TimingHistogram::kBuckets - 1)));
    CHECK(TimingHistogram::edge(0) == 0.5);
    const std::string j = h.json();
    CHECK(j.find("\"p99_ms\"") != std::string::npos && j.find("\"count\":102") != std::string::npos);
}

} // namespace

int main()
{
    position();
    tempoAndBar();
    taps();
    quantize();
    external();
    json();
    feed();
    histogram();
    return pxs_test::finish("sequence_clock");
}
