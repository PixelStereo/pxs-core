#pragma once
// A small event loop over poll(), for an application without a toolkit: sockets, timers, and functions posted from other
// threads. One thread runs it; everything of pxs-core::net calls back on that thread. macOS, Linux and Windows.
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <thread>
#include <vector>

namespace pxs::core::net {

// A socket as the system numbers it (Winsock's SOCKET is an unsigned word)
#ifdef _WIN32
using Handle = std::uintptr_t;
#else
using Handle = int;
#endif

class Loop {
public:
    using Task = std::function<void()>;
    using Poster = std::function<bool(Task)>;

    explicit Loop(std::size_t capacity = 4096); // belongs to the thread that made it until another one runs it
    ~Loop();
    Loop(const Loop &) = delete;
    Loop &operator=(const Loop &) = delete;

    // `ready` is told what happened; read until it would block
    void watch(Handle fd, std::function<void(bool readable, bool writable)> ready);
    void wantWrite(Handle fd, bool on);
    void unwatch(Handle fd); // before the fd is closed

    int after(int ms, Task task);
    int every(int ms, Task task);
    // Phase-locked frames (1..1000 Hz). Missed frames are coalesced.
    int atRate(double hz, Task task);
    void cancel(int timer);

    bool post(Task task); // false when full or closed, never blocks waiting for space
    std::size_t dropped() const;
    Poster poster() const; // the same, safe to keep once the loop is gone (the task is then dropped)
    bool onThread() const; // this thread is the loop's

    // For a host with a loop of its own (a toolkit's), which sleeps on its own and rings runOnce(0) when something is due: what this loop
    // waits on, and until when. Owner thread only.
    struct Interest {
        Handle fd;
        bool write; // also wants to know when it can be written
    };
    std::vector<Interest> interest() const; // the wake-up socket (posts from other threads, stop()), then each watched socket
    int nextDueMs() const;                  // until the first timer is due (0: now); -1: no timer
    // Told, on the owner thread, each time interest() or nextDueMs() may have changed by a call (watch, unwatch, wantWrite, after, every,
    // cancel), possibly from inside a callback of runOnce(): note it and look again later. Not told of a timer going on after it rang:
    // look again after each runOnce().
    void onChange(std::function<void()> changed);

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
        double hz = 0;
        std::int64_t origin = 0;
    };
    std::shared_ptr<Queue> m_queue;
    std::map<Handle, Watch> m_watches;
    std::map<int, Timer> m_timers;
    std::function<void()> m_changed;
    void changed() const
    {
        if (m_changed) m_changed();
    }
    int m_nextTimer = 1;
    std::uint64_t m_serial = 0;
    std::atomic<bool> m_stop{false};
    std::atomic<std::thread::id> m_thread;
};

} // namespace pxs::core::net
