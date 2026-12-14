#include <pxs/core/signal/test_signal.h>

#include <algorithm>
#include <cmath>

namespace pxs::core::signal {

namespace {
constexpr double kTwoPi = 6.283185307179586476925286766559;
}

TestSignal::TestSignal(int sampleRate) : m_rate(std::max(8000, sampleRate))
{
}

void TestSignal::setSampleRate(int rate)
{
    m_rate = std::max(8000, rate);
}

float TestSignal::next()
{
    float s = 0;
    switch (kind) {
    case Kind::White: s = white(); break;
    case Kind::Pink: s = pink(); break;
    case Kind::Tone: s = tone(); break;
    case Kind::Beep: s = tone() * envelope(); break;
    }
    return s * static_cast<float>(gain);
}

void TestSignal::fill(float *out, std::size_t count)
{
    for (std::size_t i = 0; i < count; ++i) out[i] = next();
}

float TestSignal::white()
{
    return m_dist(m_rng);
}

float TestSignal::pink()
{
    const float w = white();
    m_b0 = 0.99886f * m_b0 + w * 0.0555179f;
    m_b1 = 0.99332f * m_b1 + w * 0.0750759f;
    m_b2 = 0.96900f * m_b2 + w * 0.1538520f;
    m_b3 = 0.86650f * m_b3 + w * 0.3104856f;
    m_b4 = 0.55000f * m_b4 + w * 0.5329522f;
    m_b5 = -0.7616f * m_b5 - w * 0.0168980f;
    const float out = (m_b0 + m_b1 + m_b2 + m_b3 + m_b4 + m_b5 + m_b6 + w * 0.5362f) * 0.11f;
    m_b6 = w * 0.115926f;
    return out;
}

float TestSignal::tone()
{
    const float s = static_cast<float>(std::sin(m_phase));
    m_phase += kTwoPi * frequency / m_rate;
    if (m_phase > kTwoPi) m_phase -= kTwoPi;
    return s;
}

float TestSignal::envelope()
{
    const int on = m_rate / 5;
    const int ramp = std::max(1, m_rate / 200);
    const int i = static_cast<int>(m_count++ % m_rate);
    if (i >= on) return 0;
    return std::min({1.f, static_cast<float>(i) / static_cast<float>(ramp), static_cast<float>(on - i) / static_cast<float>(ramp)});
}

} // namespace pxs::core::signal
