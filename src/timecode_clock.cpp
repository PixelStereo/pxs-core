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
    m_rate = tc.rate;
    m_base = double(tc.toFrames());
    m_at = m_now();
    m_has = true;
}

void TcClock::generate(TcRate rate, const Timecode &start, bool run)
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    const bool restart = m_input || rate != m_rate || start.toFrames() != m_start;
    const double now = at();
    m_input = false;
    m_rate = rate;
    m_start = start.toFrames();
    m_base = restart ? double(m_start) : now;
    m_at = m_now();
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
    if (m_input ? !fresh() : !m_running) return std::nullopt;
    return TcReading{at(), m_rate, true, true};
}

TcReading TcClock::shown() const
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    return TcReading{at(), m_rate, m_input ? fresh() : m_running, true};
}

bool TcClock::following() const
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    return m_input;
}

bool TcClock::fresh() const { return m_has && m_now() - m_at < kStaleNs; }

double TcClock::at() const
{
    const bool moving = m_input ? fresh() : m_running;
    return m_base + (moving ? double(m_now() - m_at) * 1e-9 * Timecode::realFps(m_rate) : 0);
}

} // namespace pxs::core::timecode
