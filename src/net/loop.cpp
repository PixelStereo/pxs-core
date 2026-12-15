#include <pxs/core/net/loop.h>
#include <pxs/core/frame_clock.h>

#include "socket.h"

#include <algorithm>
#include <chrono>
#include <limits>
#include <mutex>
#include <vector>

namespace pxs::core::net {

struct Loop::Queue {
    explicit Queue(std::size_t limit) : capacity(limit) {}
    const std::size_t capacity;
    std::atomic<std::size_t> rejected{0};
    std::mutex mutex;
    std::vector<Task> tasks;
    // Owner-thread scratch space. Each run borrows the buffers until its
    // callbacks return, so a nested run cannot overwrite the outer snapshot.
    std::vector<PollEntry> pollBuffer;
    std::vector<std::uint64_t> serialBuffer;
    std::vector<int> dueBuffer;
    Fd waker; // a loopback datagram socket that sends to itself: what wakes poll() on every system
    bool open = true;
    void wake()
    {
        const char byte = 0;
        sendSome(waker.get(), &byte, 1); // full: it wakes already
    }
    bool add(Task task)
    {
        const std::lock_guard<std::mutex> lock(mutex);
        if (!open || tasks.size() >= capacity || !task) {
            ++rejected;
            return false;
        }
        tasks.push_back(std::move(task));
        if (tasks.size() == 1) wake();
        return true;
    }
};

Loop::Loop(std::size_t capacity) : m_queue(std::make_shared<Queue>(capacity)), m_thread(std::this_thread::get_id())
{
    Fd fd = makeSocket(AF_INET, SOCK_DGRAM);
    if (!fd || !bindTo(fd.get(), ipv4(INADDR_LOOPBACK, 0))) return;
    const sockaddr_in self = ipv4(INADDR_LOOPBACK, boundPort(fd.get()));
    if (::connect(fd.get(), generic(self), sizeof self) == 0) m_queue->waker = std::move(fd); // hears nobody else
}

Loop::~Loop()
{
    std::vector<Task> dropped;
    const std::lock_guard<std::mutex> lock(m_queue->mutex);
    m_queue->open = false;
    dropped.swap(m_queue->tasks);
}

std::int64_t Loop::nowMs()
{
    return static_cast<std::int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

void Loop::watch(Handle fd, std::function<void(bool, bool)> ready)
{
    m_watches[fd] = Watch{std::move(ready), false, ++m_serial};
    changed();
}

void Loop::wantWrite(Handle fd, bool on)
{
    const auto it = m_watches.find(fd);
    if (it == m_watches.end() || it->second.write == on) return;
    it->second.write = on;
    changed();
}

void Loop::unwatch(Handle fd)
{
    if (m_watches.erase(fd)) changed();
}

int Loop::after(int ms, Task task)
{
    m_timers[m_nextTimer] = Timer{nowMs() + ms, 0, std::move(task)};
    const int id = m_nextTimer++;
    changed();
    return id;
}

int Loop::every(int ms, Task task)
{
    const int period = std::max(1, ms);
    m_timers[m_nextTimer] = Timer{nowMs() + period, period, std::move(task)};
    const int id = m_nextTimer++;
    changed();
    return id;
}

int Loop::atRate(double hz, Task task)
{
    const auto now = nowMs();
    const FrameSchedule schedule(hz);
    const int id = m_nextTimer++;
    m_timers.emplace(id, Timer{now + schedule.nextMs(0), 0, std::move(task), schedule.rate(), now});
    changed();
    return id;
}

void Loop::cancel(int timer)
{
    if (m_timers.erase(timer)) changed();
}

std::vector<Loop::Interest> Loop::interest() const
{
    std::vector<Interest> all{{m_queue->waker.get(), false}};
    for (const auto &[fd, w] : m_watches) all.push_back({fd, w.write});
    return all;
}

int Loop::nextDueMs() const
{
    if (m_timers.empty()) return -1;
    const std::int64_t now = nowMs();
    std::int64_t soonest = std::numeric_limits<std::int64_t>::max();
    for (const auto &[id, t] : m_timers) soonest = std::min(soonest, t.due);
    return int(std::clamp<std::int64_t>(soonest - now, 0, std::numeric_limits<int>::max()));
}

void Loop::onChange(std::function<void()> changed) { m_changed = std::move(changed); }

bool Loop::post(Task task) { return m_queue->add(std::move(task)); }
std::size_t Loop::dropped() const { return m_queue->rejected.load(); }

Loop::Poster Loop::poster() const
{
    return [queue = std::weak_ptr<Queue>(m_queue)](Task task) {
        if (auto live = queue.lock()) return live->add(std::move(task));
        return false;
    };
}

bool Loop::onThread() const { return m_thread.load() == std::this_thread::get_id(); }

void Loop::stop()
{
    m_stop = true;
    m_queue->wake(); // send() only: safe in a signal handler
}

void Loop::runOnce(int maxWaitMs)
{
    m_thread = std::this_thread::get_id();
    std::int64_t wait = std::max(0, maxWaitMs);
    const std::int64_t now = nowMs();
    for (const auto &[id, t] : m_timers) wait = std::min(wait, std::max<std::int64_t>(0, t.due - now));

    std::vector<PollEntry> fds;
    std::vector<std::uint64_t> serials;
    fds.swap(m_queue->pollBuffer);
    serials.swap(m_queue->serialBuffer);
    fds.reserve(m_watches.size() + 1);
    serials.reserve(m_watches.size() + 1);
    fds.push_back({m_queue->waker.get(), POLLIN, 0});
    serials.push_back(0);
    for (const auto &[fd, w] : m_watches) {
        fds.push_back({fd, static_cast<short>(w.write ? POLLIN | POLLOUT : POLLIN), 0});
        serials.push_back(w.serial);
    }
    const int ready = pollSockets(fds, static_cast<int>(wait));
    if (ready > 0) {
        if (fds[0].revents) {
            char drained[64];
            while (receiveSome(fds[0].fd, drained, sizeof drained) > 0) {}
        }
        for (std::size_t i = 1; i < fds.size(); ++i) {
            const short got = fds[i].revents;
            if (!got) continue;
            const auto it = m_watches.find(fds[i].fd);
            if (it == m_watches.end() || it->second.serial != serials[i]) continue; // gone, or its number given again
            const auto callback = it->second.ready; // it may unwatch itself
            callback((got & (POLLIN | POLLERR | POLLHUP)) != 0, (got & POLLOUT) != 0);
        }
    }
    fds.clear();
    serials.clear();
    fds.swap(m_queue->pollBuffer);
    serials.swap(m_queue->serialBuffer);
    std::vector<Task> tasks;
    {
        const std::lock_guard<std::mutex> lock(m_queue->mutex);
        tasks.swap(m_queue->tasks);
    }
    for (Task &t : tasks) t();

    const std::int64_t after = nowMs();
    std::vector<int> due;
    due.swap(m_queue->dueBuffer);
    for (const auto &[id, t] : m_timers)
        if (t.due <= after) due.push_back(id);
    for (int id : due) {
        const auto it = m_timers.find(id);
        if (it == m_timers.end()) continue; // cancelled by one run before it
        const Task task = it->second.task;
        auto &timer = it->second;
        if (timer.hz > 0) timer.due = timer.origin + FrameSchedule(timer.hz).nextMs(after - timer.origin);
        else if (timer.every) timer.due = after + timer.every;
        else m_timers.erase(it);
        task();
    }
    due.clear();
    due.swap(m_queue->dueBuffer);
}

void Loop::run()
{
    while (!m_stop) runOnce(1000);
    m_stop = false;
}

bool Loop::runUntil(const std::function<bool()> &done, int timeoutMs)
{
    const std::int64_t end = nowMs() + timeoutMs;
    while (!done()) {
        const std::int64_t left = end - nowMs();
        if (left <= 0 || m_stop) return false;
        runOnce(static_cast<int>(std::min<std::int64_t>(left, 20)));
    }
    return true;
}

} // namespace pxs::core::net
