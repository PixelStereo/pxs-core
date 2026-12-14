#include <pxs/core/feed/published.h>
#include <pxs/core/interaction/onset_analysis.h>

#include "check.h"

#include <atomic>
#include <cmath>
#include <thread>
#include <vector>

using pxs::core::interaction::OnsetAnalysis;
using pxs::core::interaction::OnsetFlux;
namespace onset = pxs::core::interaction::onset;

namespace {

constexpr int rate = 48000;
constexpr double pi = 3.14159265358979323846; // M_PI is not standard (MSVC has it only with _USE_MATH_DEFINES)

std::vector<float> stereo(int frames, double hz, double gain)
{
    std::vector<float> s(std::size_t(frames) * 2);
    for (int i = 0; i < frames; ++i) s[std::size_t(2 * i)] = s[std::size_t(2 * i + 1)] = float(gain * std::sin(2 * pi * hz * i / rate));
    return s;
}

double fluxOfNewest(const OnsetFlux &f)
{
    double sum = 0;
    for (float v : f.flux[std::size_t(f.newest % onset::kHistory)]) sum += double(v);
    return sum;
}

void silenceMakesNoFlux()
{
    OnsetAnalysis a;
    const auto quiet = stereo(rate / 4, 440, 0);
    a.process(quiet.data(), int(quiet.size() / 2), rate);
    const OnsetFlux f = a.read();
    CHECK(f.newest > 0);
    CHECK(f.rate == rate);
    for (std::uint64_t seq = 1; seq <= f.newest && seq <= std::uint64_t(onset::kHistory); ++seq) {
        double sum = 0;
        for (float v : f.flux[std::size_t(seq % onset::kHistory)]) sum += double(v);
        CHECK(sum == 0);
    }
}

void aHitIsFluxInTheRightBand()
{
    OnsetAnalysis a;
    const auto quiet = stereo(rate / 4, 440, 0);
    a.process(quiet.data(), int(quiet.size() / 2), rate);
    const auto before = a.read().newest;
    const auto hit = stereo(onset::kWindow, 1000, 0.8); // a sudden 1 kHz tone
    a.process(hit.data(), int(hit.size() / 2), rate);
    const OnsetFlux f = a.read();
    CHECK(f.newest > before);
    double loudest = 0;
    int where = -1;
    for (std::uint64_t seq = before + 1; seq <= f.newest; ++seq)
        for (int b = 0; b < onset::kBands; ++b) {
            const double v = double(f.flux[std::size_t(seq % onset::kHistory)][std::size_t(b)]);
            if (v > loudest) loudest = v, where = b;
        }
    CHECK(loudest > 0.5);
    CHECK(where >= 0 && onset::bandEdge(where) <= 1000.f * 1.3f &&
          onset::bandEdge(where + 1) >= 1000.f / 1.3f); // the band that holds 1 kHz, or next to it
    // the same tone going on, in phase, is no more an attack
    const auto both = stereo(onset::kWindow * 4, 1000, 0.8);
    OnsetAnalysis steady;
    steady.process(quiet.data(), int(quiet.size() / 2), rate);
    steady.process(both.data(), onset::kWindow * 2, rate);
    steady.process(both.data() + std::size_t(onset::kWindow) * 4, onset::kWindow * 2, rate);
    CHECK(fluxOfNewest(steady.read()) < 0.05);
}

void aNewRateStartsAgain()
{
    OnsetAnalysis a;
    const auto tone = stereo(rate / 4, 440, 0.5);
    a.process(tone.data(), int(tone.size() / 2), rate);
    CHECK(a.read().rate == rate);
    a.process(tone.data(), int(tone.size() / 2), 44100);
    CHECK(a.read().rate == 44100);
    a.process(nullptr, 100, 44100); // nothing: no crash
    a.process(tone.data(), 0, 44100);
}

// One producer, readers on other threads: a snapshot is always one whole value
struct Pair {
    long a = 0, b = 0;
};
void readersSeeWholeValues()
{
    pxs::core::feed::Published<Pair> p;
    std::atomic<bool> stop{false};
    std::atomic<long> torn{0}, backwards{0};
    std::vector<std::thread> readers;
    for (int i = 0; i < 3; ++i)
        readers.emplace_back([&] {
            long last = 0;
            while (!stop.load()) {
                const Pair v = p.read();
                if (v.a != v.b) ++torn;
                if (v.a != 0 && v.a < last) ++backwards; // 0: a read that gave up under contention
                if (v.a != 0) last = v.a;
            }
        });
    for (long n = 1; n <= 200000; ++n) p.publish({n, n});
    stop = true;
    for (auto &t : readers) t.join();
    CHECK(torn.load() == 0);
    CHECK(backwards.load() == 0);
    // under contention the producer may keep the previous publication instead of waiting (the audio thread never waits): once the readers
    // are gone, a publication goes through
    p.publish({200001, 200001});
    CHECK(p.read().a == 200001);
}

} // namespace

int main()
{
    silenceMakesNoFlux();
    aHitIsFluxInTheRightBand();
    aNewRateStartsAgain();
    readersSeeWholeValues();
    return pxs_test::finish("onset_analysis");
}
