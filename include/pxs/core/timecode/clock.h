#pragma once
// One timecode clock: made here (rate, start, run) or following what comes in (MTC, LTC, whatever the application reads).
// Read by the outputs from their own threads: every member may be called from any thread.
#include <pxs/core/timecode/timecode.h>

#include <functional>
#include <mutex>

namespace pxs::core::timecode {

class TcClock {
public:
    // Nanoseconds from a monotonic clock. Left empty: std::chrono::steady_clock. A test gives its own.
    using Now = std::function<std::int64_t()>;
    explicit TcClock(Now now = {});

    void follow(); // what comes in is the time
    void received(const Timecode &tc);                           // left out unless it follows: one may come late, its input taken away
    void generate(TcRate rate, const Timecode &start, bool run); // the clock made here
    void locate();                                               // back to its start
    std::optional<TcReading> sent() const; // what MTC and LTC send: nothing while stopped, or while nothing comes in
    TcReading shown() const;               // what is on screen: held when stopped
    bool following() const;

    static constexpr std::int64_t kStaleNs = 200000000; // what comes in is gone when nothing was read for this long

private:
    bool movingAt(std::int64_t now) const;
    double at(std::int64_t now, bool moving) const;
    Now m_now;
    mutable std::mutex m_mutex;
    TcRate m_rate = TcRate::Fps25;
    std::int64_t m_start = 0;
    double m_base = 0;
    std::int64_t m_at = 0;
    bool m_input = false, m_running = false, m_has = false;
};

} // namespace pxs::core::timecode
