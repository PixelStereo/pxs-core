#pragma once
// The DMX outputs of an application, streamed: each one sends the last levels it was given at its own rate, whether they changed or not
// (a receiver that hears nothing for 2.5 s takes the source for gone). DmxSender lives on the application's Loop; DmxThread is one with a
// loop and a thread of its own, for an application whose loop may stall (a toolkit's interface).
//
// An output that cannot be opened, or of which nothing leaves any more (its network card is not there yet, or went), is opened again
// every two seconds.
//
// sACN: the levels and the per-channel priorities (start code 0xDD) of a universe share one sequence; a universe that is no longer sent
// (its levels gone, its output changed, off or stopped) is ended by three "stream terminated" packets, so that no receiver waits for it.
#include <pxs/core/dmx/output.h>
#include <pxs/core/net/udp.h>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace pxs::core::net {

class DmxSender {
public:
    using Cid = std::array<std::uint8_t, 16>;
    struct State {
        enum class Level { Off, Ok, Error };
        Level level = Level::Off;
        std::string error;
        std::uint64_t packets = 0; // sent since the output was opened
        Address local;
    };

    explicit DmxSender(Loop &loop); // a random sACN identity
    ~DmxSender();
    DmxSender(const DmxSender &) = delete;
    DmxSender &operator=(const DmxSender &) = delete;

    void setOutputs(const std::vector<dmx::Output> &outputs); // one that did not change goes on undisturbed
    // The levels from now on. `owned`: for sACN, the channels that are ours (a byte that is not 0), the others left to another source by
    // a priority of 0; empty: all of them
    void submit(dmx::Universes levels, dmx::Universes owned = {});
    void stop(); // the streams ended, nothing sent any more; setOutputs() starts again
    State state(std::uint64_t output) const;
    const Cid &cid() const { return m_cid; }
    void setCid(const Cid &cid) { m_cid = cid; }                   // kept between two runs, a receiver knows the source again
    bool owns(const dmx::Frame &frame, const Address &from) const; // a frame heard on the network is one of these

    // Told when the state of an output may have changed: opened, closed, a round sent
    std::function<void(std::uint64_t output)> stateChanged;

private:
    struct Link;
    void open(const dmx::Output &output);
    void bind(Link &link);
    void check(Link &link);
    void told(std::uint64_t output) const;
    void close(Link &link);
    void tick(Link &link);
    void round(Link &link);
    bool send(Link &link, int universe, const dmx::Bytes &values, std::uint8_t startCode, bool terminated);
    void terminate(Link &link, int universe);

    Loop &m_loop;
    Cid m_cid{};
    std::map<std::uint64_t, std::unique_ptr<Link>> m_links;
    dmx::Universes m_levels, m_owned;
    std::uint64_t m_ownedRevision = 0;
};

// The same, on a thread of its own, called from any other. Nothing waits for the network, except stop()
class DmxThread {
public:
    using Cid = DmxSender::Cid;
    using State = DmxSender::State;

    DmxThread();
    ~DmxThread(); // stop()
    DmxThread(const DmxThread &) = delete;
    DmxThread &operator=(const DmxThread &) = delete;

    void setOutputs(const std::vector<dmx::Output> &outputs); // cheap when nothing changed; starts the thread
    void submit(dmx::Universes levels, dmx::Universes owned = {});
    void stop(); // the streams ended, the thread joined; setOutputs() starts it again
    State state(std::uint64_t output) const;
    Cid cid() const;
    void setCid(const Cid &cid);
    bool owns(const dmx::Frame &frame, const Address &from) const;

private:
    struct Levels {
        dmx::Universes levels, owned;
    };
    void run();
    void wake(); // m_mutex held

    Loop m_loop;
    std::thread m_thread;
    mutable std::mutex m_mutex; // all that follows
    Cid m_cid;
    std::vector<dmx::Output> m_outputs;
    std::optional<Levels> m_levels; // not taken by the thread yet
    std::map<std::uint64_t, State> m_states;
    bool m_outputsChanged = false, m_quit = false;
    bool m_awake = false; // the thread was told that there is something to take
};

} // namespace pxs::core::net
