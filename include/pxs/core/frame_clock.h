#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace pxs::core {

// Round absolute frame deadlines to the loop's millisecond resolution. A late
// callback skips missed frames in constant time without shifting the phase.
class FrameSchedule {
public:
    explicit FrameSchedule(double hz) : m_hz(std::isfinite(hz) ? std::clamp(hz, 1.0, 1000.0) : 60.0) {}
    double rate() const { return m_hz; }
    std::int64_t nextMs(std::int64_t elapsedMs) const
    {
        // Use the same rounding for the candidate and the deadline. At e.g.
        // 24000/1001 Hz a frame can land a fraction below a half millisecond.
        const double frame = std::floor(double(elapsedMs) * m_hz / 1000.0) + 1;
        const auto due = std::int64_t(std::llround(frame * 1000.0 / m_hz));
        if (due > elapsedMs) return due;
        return std::int64_t(std::llround((frame + 1) * 1000.0 / m_hz));
    }

private:
    double m_hz;
};

// An explicit sample time also lets an application drive several clocks from the same frame.
class FrameClock {
public:
    using Clock = std::chrono::steady_clock;
    void start(Clock::time_point now = Clock::now()) { m_last = now; }
    double tick(Clock::time_point now = Clock::now())
    {
        const std::chrono::duration<double> elapsed = now - m_last;
        m_last = now;
        return elapsed.count();
    }

private:
    Clock::time_point m_last{};
};

} // namespace pxs::core
