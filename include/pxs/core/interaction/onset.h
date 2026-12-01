#pragma once
// Hit detection (onsets), the half that runs in an interaction: from the spectral flux of the last hops of a sound, per band, to a
// trigger with a velocity. The analysis that makes the flux (a short spectrum of the sound, in the audio thread) is the application's
// (pxs-qt has one); this is the detector each interaction keeps for its own frequency region.
//
// OnsetDetector sums the flux of the bands of its region, learns its own mean and spread over about a second and a half, and picks the
// peaks that stand out (an adaptive threshold set by its sensitivity), no closer than a minimum gap, with a velocity relative to the
// hardest hits it has heard. Its result is a pulse of a few milliseconds' hold at the hit's velocity, 0 otherwise: the trigger an
// Envelope filter turns into a flash, a pulse, an impact. Spectral flux is the classical onset function (Masri 1996, Dixon 2006, Bello et
// al. 2005); this is a small implementation of it, with no dependency. From NyxMap, where it was written first.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace pxs::core::interaction {

namespace onset {
inline constexpr int kWindow = 1024, kHop = 256, kBins = kWindow / 2 + 1, kBands = 24, kHistory = 32;
inline constexpr float kLowHz = 30, kHighHz = 18000;
// The edges of band b (0..kBands), logarithmic
inline float bandEdge(int b) { return kLowHz * std::pow(kHighHz / kLowHz, float(b) / kBands); }
// The overlap of [lo, hi] Hz with each band, 0..1 (the part of the band the region covers, on the log scale)
inline std::array<float, kBands> selection(float lo, float hi)
{
    std::array<float, kBands> w{};
    if (!std::isfinite(lo) || !std::isfinite(hi) || hi <= lo) return w;
    for (int b = 0; b < kBands; ++b) {
        const float a = bandEdge(b), z = bandEdge(b + 1);
        const float overlap = std::min(hi, z) - std::max(lo, a);
        if (overlap <= 0) continue;
        // On the log scale: the share of the band's width
        w[std::size_t(b)] = std::clamp(std::log(std::min(hi, z) / std::max(lo, a)) / std::log(z / a), 0.f, 1.f);
    }
    return w;
}
} // namespace onset

// The flux of the last hops, per band. flux[seq % kHistory] is hop `seq`; `newest` is the last one made (0: none)
struct OnsetFlux {
    std::uint64_t newest = 0;
    int rate = 48000;
    std::array<std::array<float, onset::kBands>, onset::kHistory> flux{};
    double hopSeconds() const { return rate > 0 ? double(onset::kHop) / rate : 0.0; }
};

// In the interaction (one per interaction, and per XY axis): from the flux of the bands of a region to a trigger
class OnsetDetector
{
public:
    // The pulse, now: the velocity (0..1) for a moment after a hit, 0 otherwise. `sensitivity` 0..1: how far above its usual a rise has
    // to stand out (1 hears the faintest hits, 0 only the hard ones); `gap`: the shortest time between two hits, seconds; `dt`: the time
    // since the last call
    double step(const OnsetFlux &flux, double lowHz, double highHz, double sensitivity, double gap, double dt)
    {
        if (flux.newest == 0 || flux.rate <= 0) return m_out = 0;
        if (lowHz != m_low || highHz != m_high) {
            m_low = lowHz;
            m_high = highHz;
            m_weights = onset::selection(float(lowHz), float(highHz));
            m_weightSum = 0;
            for (float w : m_weights) m_weightSum += double(w);
        }
        if (flux.newest < m_seen) m_seen = 0, m_started = false; // an analysis restarted
        if (!m_started) { // starts at the newest hop: what was before the interaction was listening is not its business
            m_started = true;
            m_seen = flux.newest;
            m_hops = 0;
            return m_out = 0;
        }
        constexpr std::uint64_t history = onset::kHistory;
        const double hopSeconds = flux.hopSeconds();
        const std::uint64_t oldest = flux.newest >= history ? flux.newest - history + 1 : 1;
        for (std::uint64_t s = std::max(m_seen + 1, oldest); s <= flux.newest; ++s) {
            double f = 0;
            const auto &row = flux.flux[std::size_t(s % history)];
            for (std::size_t b = 0; b < std::size_t(onset::kBands); ++b) f += double(m_weights[b]) * double(row[b]);
            hop(f, hopSeconds, std::clamp(sensitivity, 0.0, 1.0), std::max(0.04, gap));
        }
        m_seen = flux.newest;
        m_hold -= dt;
        if (m_hold <= 0) m_out = 0;
        return m_out;
    }
    void reset() { *this = OnsetDetector(); }

private:
    static constexpr double kHoldSeconds = 0.04, kStatsSeconds = 1.5, kPeakSeconds = 6.0, kWarmupSeconds = 0.4;
    void hop(double f, double hopSeconds, double sensitivity, double gap)
    {
        ++m_hops;
        m_since += hopSeconds;
        const double k = 3.4 - 2.6 * sensitivity; // how many spreads above the mean
        const double floor = 0.15 * m_weightSum;  // the smallest rise that can be a hit: a fraction of a log unit a band
        const double threshold = m_mean + k * std::sqrt(std::max(0.0, m_var)) + floor;
        // The peak is the hop before this one: a rise that the next hop does not beat
        if (double(m_hops) > kWarmupSeconds / hopSeconds && m_f1 > m_thr1 && m_f1 >= m_f2 && m_f1 > f && m_since >= gap) {
            m_peakRef = std::max(m_peakRef, m_f1);
            // The log scale turns a ratio of amplitudes into a difference: the velocity is the amplitude of this hit relative to the
            // hardest it has heard (per band, so that a wide region and a narrow one compare alike)
            m_out = std::clamp(std::exp((m_f1 - m_peakRef) / std::max(m_weightSum, 1.0)), 0.1, 1.0);
            m_hold = kHoldSeconds;
            m_since = 0;
        }
        // What it learns: its own mean and spread, not pulled up by the hits themselves (clipped at the threshold)
        const double a = 1.0 - std::exp(-hopSeconds / kStatsSeconds);
        const double learned = std::min(f, threshold);
        const double d = learned - m_mean;
        m_mean += a * d;
        m_var += a * (d * d - m_var);
        m_peakRef *= std::exp(-hopSeconds / kPeakSeconds);
        m_f2 = m_f1;
        m_f1 = f;
        m_thr1 = threshold;
    }
    double m_low = -1, m_high = -1;
    std::array<float, onset::kBands> m_weights{};
    double m_weightSum = 0;
    bool m_started = false;
    std::uint64_t m_seen = 0, m_hops = 0;
    double m_mean = 0, m_var = 0, m_peakRef = 0, m_since = 1e9, m_hold = 0, m_out = 0;
    double m_f1 = 0, m_f2 = 0, m_thr1 = 1e9;
};

} // namespace pxs::core::interaction
