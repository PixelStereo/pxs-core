// A test signal for an audio output: white or pink noise, a tone, a beep. One mono stream of samples that the
// application spreads over the channels it wants; it starts low (-30 dB) so that a loudspeaker is not hurt by a first
// click. No sound card here: pxs-core::audio plays it, or an application's own sink.
#pragma once

#include <cstdint>
#include <random>

namespace pxs::core::signal {

enum class Kind { White, Pink, Tone, Beep };

class TestSignal {
public:
    Kind kind = Kind::Pink;
    double frequency = 1000; // Hz, the tone and the beep
    double gain = 0.0316;    // linear: -30 dB

    explicit TestSignal(int sampleRate = 48000);
    void setSampleRate(int rate); // at least 8000 Hz
    int sampleRate() const { return m_rate; }

    // The next sample, in [-gain, gain] (a pink one may pass it a little: its filter is not normalised to the peak)
    float next();
    // The next `count` samples
    void fill(float *out, std::size_t count);

private:
    float white();
    float pink(); // Paul Kellet's economical filter: -3 dB per octave to within ~0.05 dB from 10 Hz to Nyquist
    float tone();
    float envelope(); // a beep of 200 ms each second, 5 ms ramps (no click)

    int m_rate;
    double m_phase = 0;
    std::int64_t m_count = 0;
    std::mt19937 m_rng{12345};
    std::uniform_real_distribution<float> m_dist{-1.f, 1.f};
    float m_b0 = 0, m_b1 = 0, m_b2 = 0, m_b3 = 0, m_b4 = 0, m_b5 = 0, m_b6 = 0;
};

} // namespace pxs::core::signal
