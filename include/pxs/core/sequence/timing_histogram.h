#pragma once
// Durations in milliseconds counted in fixed buckets (fine around 8.3, 16.7, 20, 33.3 and 40 ms; the last: beyond): how late a cue fired,
// how long its work took, how long a frame took.
#include <array>
#include <cstdint>
#include <string>

namespace pxs::core::sequence {

struct TimingHistogram {
    static constexpr int kBuckets = 27;
    std::array<std::uint64_t, kBuckets> buckets{};
    std::uint64_t count = 0;
    double total = 0, max = 0;
    void add(double ms); // not a finite number: ignored; below 0: 0
    double percentile(double p) const; // upper edge of its bucket, never above max (0: none)
    double mean() const { return count ? total / double(count) : 0; }
    std::string json() const; // {"count","mean_ms","p50_ms","p95_ms","p99_ms","max_ms"}, to hundredths
    static double edge(int k); // upper edge of bucket k (ms; infinity for the last)
    static std::int64_t nowNs(); // the steady clock
};

} // namespace pxs::core::sequence
