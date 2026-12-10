#pragma once
// A small event loop over poll(), for an application without a toolkit: sockets, timers, and functions posted from other
// threads. One thread runs it; everything of pxs-core::net calls back on that thread. POSIX (macOS, Linux).
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <thread>

namespace pxs::core::net {

class Loop {
public:
    using Task = std::function<void()>;
    using Poster = std::function<void(Task)>;

    Loop(); // belongs to the thread that made it until another one runs it
    ~Loop();
    Loop(const Loop &) = delete;
    Loop &operator=(const Loop &) = delete;

    // `ready` is told what happened; read until it would block
    void watch(int fd, std::function<void(bool readable, bool writable)> ready);
    void wantWrite(int fd, bool on);
    void unwatch(int fd); // before the fd is closed

    int after(int ms, Task task);
    int every(int ms, Task task);
    void cancel(int timer);

    void post(Task task);  // from any thread
    Poster poster() const; // the same, safe to keep once the loop is gone (the task is then dropped)
    bool onThread() const; // this thread is the loop's

    void run();                      // until stop()
    void stop();                     // from any thread, or from a signal handler
    void runOnce(int maxWaitMs);     // what is ready now, waiting this long at most
    bool runUntil(const std::function<bool()> &done, int timeoutMs); // false: the time ran out

    static std::int64_t nowMs(); // monotonic

private:
    struct Queue;
    struct Watch {
        std::function<void(bool, bool)> ready;
        bool write = false;
        std::uint64_t serial = 0;
    };
    struct Timer {
        std::int64_t due = 0;
        int every = 0;
        Task task;
    };
    std::shared_ptr<Queue> m_queue;
    std::map<int, Watch> m_watches;
    std::map<int, Timer> m_timers;
    int m_nextTimer = 1;
    std::uint64_t m_serial = 0;
    std::atomic<bool> m_stop{false};
    std::atomic<std::thread::id> m_thread;
};

} // namespace pxs::core::net
