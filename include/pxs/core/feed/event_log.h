#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

namespace pxs::core {

// Bounded chronological journal. Merge runs under the journal lock before rate limiting.
template<class Text>
class EventLog {
public:
    struct Entry {
        std::uint64_t seq = 0;
        std::int64_t time = 0;
        int channel = 0;
        Text message;
        int repeats = 1;
    };
    struct Counters {
        std::uint64_t received = 0, merged = 0, discarded = 0, overwritten = 0;
    };
    EventLog(int capacity, int rate)
        : ring(static_cast<size_t>(std::max(1, capacity))), limit(std::max(1, rate)) {}

    template<class Merge>
    void append(int channel, const Text &message, std::int64_t now, Merge merge)
    {
        std::lock_guard lock(mutex);
        ++stats.received;
        if (count) {
            auto &last = ring[(head + count - 1) % ring.size()];
            if (channel == last.channel && now >= last.time && now - last.time < 1000
                && merge(last.message, message)) {
                last.time = now;
                last.message = message;
                ++last.repeats;
                ++stats.merged;
                ++revision;
                return;
            }
        }
        if (now < start || now - start >= 1000) {
            start = now;
            inWindow = 0;
        }
        if (inWindow >= limit) {
            ++stats.discarded;
        } else {
            ++inWindow;
            ring[(head + count) % ring.size()] = {next++, now, channel, message, 1};
            if (count == ring.size()) {
                head = (head + 1) % ring.size();
                ++stats.overwritten;
            } else ++count;
        }
        ++revision;
    }
    void clear()
    {
        std::lock_guard lock(mutex);
        std::fill(ring.begin(), ring.end(), Entry{});
        head = count = 0;
        stats = {};
        inWindow = 0;
        ++revision;
    }
    std::vector<Entry> entries() const
    {
        std::lock_guard lock(mutex);
        std::vector<Entry> result;
        result.reserve(count);
        for (size_t i = 0; i < count; ++i) result.push_back(ring[(head + i) % ring.size()]);
        return result;
    }
    Counters counters() const { std::lock_guard lock(mutex); return stats; }
    std::uint64_t generation() const { return revision.load(); }
    int capacity() const { return static_cast<int>(ring.size()); }

private:
    mutable std::mutex mutex;
    std::vector<Entry> ring;
    size_t head = 0, count = 0;
    const int limit;
    int inWindow = 0;
    std::int64_t start = 0;
    std::uint64_t next = 1;
    Counters stats;
    std::atomic<std::uint64_t> revision{0};
};

} // namespace pxs::core
