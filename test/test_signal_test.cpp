// The test signal of an audio output: a tone at its frequency, a beep of 200 ms each second, noise centred and bounded, pink noise
// falling with the frequency
#include "check.h"

#include <pxs/core/signal/test_signal.h>

#include <cmath>
#include <vector>

using namespace pxs::core::signal;

namespace {

std::vector<float> take(TestSignal &s, std::size_t n)
{
    std::vector<float> out(n);
    s.fill(out.data(), n);
    return out;
}

// The power of a signal at one frequency (a single Fourier bin): how much of it is there
double power(const std::vector<float> &x, double hz, double rate)
{
    double re = 0, im = 0;
    for (std::size_t i = 0; i < x.size(); ++i) {
        const double a = 6.283185307179586 * hz * static_cast<double>(i) / rate;
        re += x[i] * std::cos(a);
        im += x[i] * std::sin(a);
    }
    return (re * re + im * im) / static_cast<double>(x.size());
}

void aToneIsAtItsFrequencyAndGain()
{
    TestSignal s(48000);
    s.kind = Kind::Tone;
    s.frequency = 1000;
    s.gain = 0.5;
    const auto x = take(s, 48000);
    float peak = 0;
    for (float v : x) peak = std::max(peak, std::abs(v));
    CHECK(std::abs(peak - 0.5f) < 1e-3f);
    CHECK(power(x, 1000, 48000) > 100 * power(x, 1300, 48000));
    CHECK(power(x, 1000, 48000) > 100 * power(x, 700, 48000));
}

void aBeepIsTwoHundredMillisecondsEachSecond()
{
    TestSignal s(48000);
    s.kind = Kind::Beep;
    s.gain = 1;
    const auto x = take(s, 96000); // two seconds
    const auto loud = [&](std::size_t from, std::size_t to) {
        float peak = 0;
        for (std::size_t i = from; i < to; ++i) peak = std::max(peak, std::abs(x[i]));
        return peak;
    };
    CHECK(loud(1000, 8000) > 0.9f);                 // inside the first 200 ms (9600 samples)
    CHECK(loud(10000, 48000) == 0.f);               // then silence until the next second
    CHECK(loud(48000 + 1000, 48000 + 8000) > 0.9f); // and again
    CHECK(std::abs(x[0]) < 1e-6f);                  // it starts on a ramp: no click
}

void whiteNoiseIsCentredAndBounded()
{
    TestSignal s(48000);
    s.kind = Kind::White;
    s.gain = 1;
    const auto x = take(s, 100000);
    double sum = 0;
    float peak = 0;
    for (float v : x) sum += v, peak = std::max(peak, std::abs(v));
    CHECK(std::abs(sum / static_cast<double>(x.size())) < 0.01);
    CHECK(peak <= 1.f);
}

void pinkNoiseFallsWithFrequency()
{
    TestSignal s(48000);
    s.kind = Kind::Pink;
    s.gain = 1;
    const auto x = take(s, 1 << 16);
    // -3 dB per octave: the power in a band halves each octave (a bin is one frequency, so average a few around the centre)
    const auto band = [&](double centre) {
        double sum = 0;
        for (int k = -8; k <= 8; ++k) sum += power(x, centre + k * 7.3, 48000);
        return sum / 17;
    };
    const double a = band(200), b = band(400), c = band(800), d = band(1600);
    CHECK(a > b && b > c && c > d);
    CHECK(a / d > 4 && a / d < 16); // three octaves of -3 dB is a factor 8, within the spread of one noise take
}

void sameSeedSameSignal()
{
    TestSignal a, b;
    CHECK(take(a, 1000) == take(b, 1000)); // reproducible: a test can rely on it
    TestSignal c(8000);
    c.setSampleRate(100); // never below 8 kHz
    CHECK(c.sampleRate() == 8000);
}

} // namespace

int main()
{
    aToneIsAtItsFrequencyAndGain();
    aBeepIsTwoHundredMillisecondsEachSecond();
    whiteNoiseIsCentredAndBounded();
    pinkNoiseFallsWithFrequency();
    sameSeedSameSignal();
    return pxs_test::finish("test_signal");
}
