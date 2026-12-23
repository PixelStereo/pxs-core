#include <pxs/core/timecode/clock.h>

#include <chrono>

namespace pxs::core::timecode {

TcClock::TcClock(Now now) : m_now(std::move(now))
{
    if (!m_now)
        m_now = [] {
            return std::int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
        };
}

void TcClock::follow()
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    if (m_input) return;
    m_input = true;
    m_running = m_has = false;
    m_base = 0;
}

void TcClock::received(const Timecode &tc)
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_input) return;
    m_rate = tc.rate;
    m_base = double(tc.toFrames());
    m_at = m_now();
    m_has = true;
}

void TcClock::generate(TcRate rate, const Timecode &start, bool run)
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    const auto first = start.toFrames();
    const bool restart = m_input || rate != m_rate || first != m_start;
    const auto now = m_now();
    const double position = restart ? double(first) : at(now, movingAt(now));
    m_input = false;
    m_rate = rate;
    m_start = first;
    m_base = position;
    m_at = now;
    m_running = run;
}

void TcClock::locate()
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    m_base = double(m_start);
    m_at = m_now();
}

std::optional<TcReading> TcClock::sent() const
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_input && !m_running) return std::nullopt;
    const auto now = m_now();
    if (!movingAt(now)) return std::nullopt;
    return TcReading{at(now, true), m_rate, true, true};
}

TcReading TcClock::shown() const
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_input && !m_running) return TcReading{m_base, m_rate, false, true};
    const auto now = m_now();
    const bool moving = movingAt(now);
    return TcReading{at(now, moving), m_rate, moving, true};
}

bool TcClock::following() const
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    return m_input;
}

bool TcClock::movingAt(std::int64_t now) const
{
    return m_input ? m_has && now - m_at < kStaleNs : m_running;
}

double TcClock::at(std::int64_t now, bool moving) const
{
    return m_base + (moving ? double(now - m_at) * 1e-9 * Timecode::realFps(m_rate) : 0);
}

} // namespace pxs::core::timecode
