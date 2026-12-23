// What the DMX sources of a network send, kept and merged: every Art-Net sender (its address and port) and every sACN source
// (its CID) is a stream per universe, with the frame it sent last, when, and when each channel last changed. A universe's level
// is made of the streams that are live: sACN priority first (only the highest priority's sources count), then the highest level
// of each channel (HTP) or the last source to change it (LTP). The levels an sACN source synchronizes wait for its Sync packet, so
// that its universes change together (`synchronize`). No sockets and no clock of its own: the application reads the
// datagrams, decodes them (`decode`) and says what time it is, in milliseconds, with each call.
#pragma once

#include <pxs/core/dmx/frame.h>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace pxs::core::dmx {

enum class MergeMode { HTP = 0, LTP = 1 }; // highest level wins; last source to change a channel wins

// What one source sends
struct Stream {
    Frame frame;           // the last one
    std::string ip;        // "192.168.1.20:6454" (Art-Net), "192.168.1.20" (sACN)
    std::int64_t seen = 0; // `now` when it came
    std::uint64_t packets = 0;
    bool own = false;                                   // sent by this application
    std::array<std::uint64_t, kChannelCount> changed{}; // when each channel last changed (an arrival counter)
};

class Sources {
public:
    static constexpr std::int64_t kStaleMs = 2500;   // a stream not heard for that long is not live
    static constexpr std::int64_t kForgetMs = 60000; // not heard for that long: forgotten
    static constexpr std::size_t kMaxStreams = 2048;

    enum class Outcome {
        Taken,      // the frame is the stream's last
        Held,       // it waits for the Sync packet of `frame.sync`
        Terminated, // an sACN source ended the stream: it is forgotten
        Reordered,  // older than the last one of that stream (a packet that came late)
        Full,       // a new stream, and there are kMaxStreams already
    };
    struct Result {
        Outcome outcome = Outcome::Taken;
        int changed = 0;                // channels that differ from the stream's last frame (all of them for its first)
        std::vector<int> firstChanged;  // the first eight, zero based, for a log line
        const Stream *stream = nullptr; // the stream, for Taken
    };
    // Whether a frame is the application's own, for a stream not known as such yet (the CID or the address and port of its sender)
    using OwnTest = std::function<bool(const Frame &)>;

    // One decoded frame from `from` (an address as text) on `port` at `now`. `ownLabel` names the stream if it is the application's
    Result ingest(const Frame &frame, const std::string &from, std::uint16_t port, std::int64_t now, const OwnTest &own = {},
                  const std::string &ownLabel = {});

    // A Sync packet: the frames that wait for it are taken. The universes they are of; empty: nothing waited, or it came late.
    // Until the first one, and once they no longer come (kStaleMs) if the frames say so (`forceSync`), nothing waits (E1.31, 11.1)
    std::set<int> synchronize(const Sync &sync, std::int64_t now);
    // The universes the sources name for their Sync packets: the multicast groups to join besides those of the levels
    std::set<int> syncUniverses() const;

    const std::map<std::string, Stream> &streams() const { return m_streams; }
    bool live(const Stream &stream, std::int64_t now) const { return now - stream.seen < kStaleMs; }
    void prune(std::int64_t now); // forgets the old streams
    std::uint64_t reordered() const { return m_reordered; }

    // The level of a universe as the sources that are live make it. Empty without a live source (`live` says so too).
    // `externalOnly` leaves out the application's own.
    Bytes merged(bool sacn, int universe, MergeMode mode, bool externalOnly, std::int64_t now, bool *live = nullptr) const;

private:
    // A frame and who sent it, as ingest() was given them
    struct Arrival {
        Frame frame;
        std::string from;
        std::uint16_t port = 0;
        bool own = false;
        std::string ownLabel;
        std::int64_t at = 0;
    };
    struct Synchronization {
        std::int64_t seen = 0; // `now` when the last Sync packet came
        Bytes cid;
        std::uint8_t sequence = 0;
    };
    bool waits(const Frame &frame, std::int64_t now) const;
    Result take(const std::string &key, const Arrival &arrival, std::int64_t now);

    std::map<std::string, Stream> m_streams;
    std::map<std::string, Arrival> m_held;    // the last frame of a stream, when it waits
    std::map<int, Synchronization> m_syncs; // by the universe of their packets, while a source names it
    std::uint64_t m_arrival = 0;
    std::uint64_t m_reordered = 0;
};

} // namespace pxs::core::dmx
