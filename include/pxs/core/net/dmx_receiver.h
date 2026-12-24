#pragma once
// Listens to Art-Net and sACN on one network card and keeps what every source sends (dmx::Sources): the levels of a universe, Art-Net's
// timecode, the groups sACN's sources name for their Sync packets. Several programs may listen on the ports. One thread, the loop's.
#include <pxs/core/dmx/sources.h>
#include <pxs/core/net/loop.h>
#include <pxs/core/net/udp.h>
#include <pxs/core/timecode/timecode.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace pxs::core::net {

class DmxReceiver
{
public:
    struct Options {
        std::string interfaceAddress; // IPv4, of the card
        bool artNet = true, sacn = true;
        std::uint16_t artNetPort = 6454, sacnPort = 5568;
    };
    explicit DmxReceiver(Loop &loop);
    ~DmxReceiver();
    DmxReceiver(const DmxReceiver &) = delete;
    DmxReceiver &operator=(const DmxReceiver &) = delete;

    // False with the reason when a port cannot be used. What was heard before is forgotten
    bool open(const Options &options, std::string *error = nullptr);
    void close();
    bool isOpen() const { return m_art.isOpen() || m_sacn.isOpen(); }
    Address artNet() const { return m_art.local(); }

    // The sACN universes to receive, no others (their groups); the groups of the Sync packets are joined by themselves
    bool listen(const std::set<int> &universes, std::string *error = nullptr);
    bool listensTo(int universe) const { return m_groups.count(universe) != 0; }

    const dmx::Sources &sources() const { return m_sources; }
    std::int64_t now() const { return Loop::nowMs() - m_start; } // the time of the sources
    dmx::Bytes merged(bool sacn, int universe, dmx::MergeMode mode, bool externalOnly, bool *live = nullptr) const
    {
        return m_sources.merged(sacn, universe, mode, externalOnly, now(), live);
    }
    void prune(); // forgets the old streams

    struct Stats {
        std::uint64_t datagrams = 0, received = 0, invalid = 0, otherInterface = 0, reordered = 0;
    };
    Stats stats() const;

    // Whether a frame is the application's own (the merge of the others leaves it out), and the name it goes by
    std::function<bool(const dmx::Frame &frame, const Address &from)> own;
    std::string ownLabel = "output";

    // Each may close or destroy the receiver
    std::function<void(bool sacn, int universe)> frame;               // another's: the levels changed, or are sent again
    std::function<void(const timecode::Timecode &timecode)> timecode; // Art-Net's, of the master stream
    std::function<void(const std::string &line)> logged;              // a line for each datagram; made only if this is set
    std::function<void(const std::string &text)> problem;             // something that does not stop it

    // One datagram, as the sockets give it (a test's too). `card`: the interface it arrived on, by its index; 0: unknown. True: taken in,
    // now or once its Sync packet comes
    bool ingest(const std::uint8_t *data, std::size_t size, const Address &from, bool sacn, std::uint32_t card = 0);

private:
    bool follow(std::string *error); // joins the groups asked for and those of the Sync packets, leaves the others
    bool synchronize(const dmx::Sync &sync, const Address &from);
    template <class Line> void say(const Line &line);

    UdpSocket m_art, m_artUnicast, m_sacn;
    std::uint32_t m_card = 0, m_address = 0;
    dmx::Sources m_sources;
    std::int64_t m_start = Loop::nowMs();
    std::set<int> m_universes, m_groups, m_syncGroups; // asked for, joined, named by the sources
    Stats m_stats;
    std::shared_ptr<int> m_alive = std::make_shared<int>();
};

} // namespace pxs::core::net
