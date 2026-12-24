#pragma once
// The MIDI ports the devices' endpoints are reached through: opened when an endpoint is there, closed with the last one that names them, and
// taken back when a controller that was unplugged returns (`look`, `dropUnplugged`: the owner asks, every few seconds). A virtual endpoint
// has its two ports, input and output, as long as it is kept. One owner thread, but for what the ports hear: it is posted to that thread.
#include <pxs/core/device/device.h>
#include <pxs/core/midi/message.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace pxs::core::device {

// The ports of the machine and the application's own (midi/ports.h). A test plugs and unplugs ports of its own
class MidiSystem
{
public:
    using Heard = std::function<void(const std::uint8_t *message, std::size_t size)>; // on the port's thread

    class Out
    {
    public:
        virtual ~Out() = default;
        virtual void send(const midi::Bytes &message) = 0;
        virtual bool connected() = 0; // false once it is unplugged, for good
    };
    class In // hears until it is destroyed; not once it is
    {
    public:
        virtual ~In() = default;
        virtual std::string name() const = 0;
    };

    virtual ~MidiSystem() = default;
    virtual bool available() const = 0;
    virtual std::vector<std::string> inputNames() const = 0;
    // None: it cannot be opened (`error`). An empty name: the first port. `own`: a virtual port of the application, made if there is none
    virtual std::unique_ptr<Out> output(const std::string &name, bool own, std::string *error) = 0;
    virtual std::unique_ptr<In> input(const std::string &name, bool own, Heard heard, std::string *error) = 0;
};
std::shared_ptr<MidiSystem> machineMidi();

class MidiPorts
{
public:
    using Post = std::function<bool(std::function<void()>)>; // to the owner's thread, from any (net::Loop::poster)
    explicit MidiPorts(Post post, std::shared_ptr<MidiSystem> system = machineMidi());
    ~MidiPorts();
    MidiPorts(const MidiPorts &) = delete;
    MidiPorts &operator=(const MidiPorts &) = delete;

    bool available() const { return m_system->available(); }

    // ---- what is sent. Opening a port may turn the system's run loop: the devices may have changed when open() and look() return
    std::string open(const Endpoint &endpoint);  // opens what is not; why it cannot, or empty
    bool isOpen(const Endpoint &endpoint) const; // its output
    struct Look {
        bool news = false; // it was lost, or it is back
        bool back = false; // opened again: it has been told nothing
        std::string error;
    };
    Look look(const Endpoint &endpoint); // a port of the machine: still there, or opened again
    bool send(const Endpoint &endpoint, const midi::Bytes &message); // a fine control change is its two messages. False: not open
    void close(const Endpoint &endpoint);
    void keep(const std::vector<const Endpoint *> &endpoints); // the outputs of no other stay open

    // ---- what is heard
    std::function<void(std::uint64_t endpoint, const midi::Message &message)> received;
    std::function<void(std::uint64_t endpoint)> closed; // an input: what it had begun to say is over
    void listen(const std::vector<Endpoint> &endpoints); // on these, and no other
    bool listens(std::uint64_t endpoint) const { return m_inputs.count(endpoint) != 0; }
    std::size_t inputs() const { return m_inputs.size(); }
    void stopListening(std::uint64_t endpoint); // the next listen() opens it again
    bool dropUnplugged();                       // the inputs that are no longer the machine's; false: none

    void clear();

private:
    struct Input {
        std::string key;
        bool own = false;
        std::unique_ptr<MidiSystem::In> port;
        std::shared_ptr<int> alive; // what it posted is not said once it is gone
    };
    struct Output {
        std::shared_ptr<MidiSystem::Out> out;
        std::shared_ptr<MidiSystem::In> in; // of a virtual endpoint: there for others to see, patched or not
    };

    Post m_post;
    std::shared_ptr<MidiSystem> m_system;
    std::map<std::string, Output> m_outputs; // by the port's key
    std::map<std::uint64_t, Input> m_inputs; // by endpoint
};

} // namespace pxs::core::device
