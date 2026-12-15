#pragma once
#include <chrono>

namespace pxs::core {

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
