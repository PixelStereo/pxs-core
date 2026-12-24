#include <pxs/core/device/midi_ports.h>
#include <pxs/core/midi/ports.h>

#include <algorithm>
#include <set>
#include <utility>

namespace pxs::core::device {

namespace {

class Machine final : public MidiSystem
{
    struct MachineOut final : Out {
        explicit MachineOut(std::shared_ptr<midi::Output> p) : port(std::move(p)) {}
        void send(const midi::Bytes &message) override { port->send(message); }
        bool connected() override { return port->connected(); }
        std::shared_ptr<midi::Output> port;
    };
    struct MachineIn final : In {
        MachineIn(std::shared_ptr<midi::SharedInput> p, Heard heard) : port(std::move(p)), listening(bool(heard))
        {
            if (listening) token = port->listen(std::move(heard));
        }
        MachineIn(const MachineIn &) = delete;
        MachineIn &operator=(const MachineIn &) = delete;
        ~MachineIn() override
        {
            if (listening) port->stop(token);
        }
        std::string name() const override { return port->name(); }
        std::shared_ptr<midi::SharedInput> port;
        bool listening;
        int token = 0;
    };

public:
    bool available() const override { return midi::available(); }
    std::vector<std::string> inputNames() const override { return midi::inputNames(); }
    std::unique_ptr<Out> output(const std::string &name, bool own, std::string *error) override
    {
        std::shared_ptr<midi::Output> port;
        if (own) {
            port = midi::virtualOutput(name, error);
        } else {
            port = std::make_shared<midi::Output>();
            if (!port->open(name, error)) port.reset();
        }
        return port ? std::make_unique<MachineOut>(std::move(port)) : nullptr;
    }
    std::unique_ptr<In> input(const std::string &name, bool own, Heard heard, std::string *error) override
    {
        auto port = own ? midi::virtualInput(name, error) : midi::openInput(name, error);
        return port ? std::make_unique<MachineIn>(std::move(port), std::move(heard)) : nullptr;
    }
};

// The port an endpoint opens: one of the machine by its name, or the application's own by the endpoint's
std::string keyOf(const Endpoint &e) { return e.isVirtual() ? std::string(kVirtualMidiPort) + ":" + e.name : e.midiPort; }

} // namespace

std::shared_ptr<MidiSystem> machineMidi() { return std::make_shared<Machine>(); }

MidiPorts::MidiPorts(Post post, std::shared_ptr<MidiSystem> system) : m_post(std::move(post)), m_system(std::move(system)) {}

MidiPorts::~MidiPorts()
{
    m_inputs.clear();
}

std::string MidiPorts::open(const Endpoint &endpoint)
{
    if (!m_system->available()) return "Built without MIDI";
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization): the devices may change while a port opens, and `endpoint` go with them
    const Endpoint e = endpoint;
    const std::string key = keyOf(e);
    if (isOpen(e)) return {};
    std::string error;
    Output ports;
    ports.out = m_system->output(e.isVirtual() ? virtualPortName(e, Direction::Out) : e.midiPort, e.isVirtual(), &error);
    if (ports.out && e.isVirtual()) {
        ports.in = m_system->input(virtualPortName(e, Direction::In), true, {}, &error);
        if (!ports.in) ports.out.reset();
    }
    if (!ports.out) return !error.empty() ? error : e.isVirtual() ? "Cannot make the virtual MIDI ports" : "Cannot open the MIDI port";
    m_outputs[key] = std::move(ports);
    return {};
}

bool MidiPorts::isOpen(const Endpoint &endpoint) const { return m_outputs.count(keyOf(endpoint)) != 0; }

MidiPorts::Look MidiPorts::look(const Endpoint &endpoint)
{
    const Endpoint e = endpoint; // NOLINT(performance-unnecessary-copy-initialization): as in open()
    const auto port = m_outputs.find(keyOf(e));
    const bool had = port != m_outputs.end();
    if (had && (e.isVirtual() || port->second.out->connected())) return {};
    close(e); // closed before it is opened again
    Look look;
    look.error = open(e);
    look.back = look.error.empty();
    look.news = had || look.back;
    return look;
}

bool MidiPorts::send(const Endpoint &endpoint, const midi::Bytes &message)
{
    const auto port = m_outputs.find(keyOf(endpoint));
    if (port == m_outputs.end()) return false;
    const auto out = port->second.out;
    if (message.size() == 6 && message[0] != 0xF0) { // not a system exclusive message of that size
        out->send({message.begin(), message.begin() + 3});
        out->send({message.begin() + 3, message.end()});
    } else if (!message.empty()) {
        out->send(message);
    }
    return true;
}

void MidiPorts::close(const Endpoint &endpoint) { m_outputs.erase(keyOf(endpoint)); }

void MidiPorts::keep(const std::vector<const Endpoint *> &endpoints)
{
    std::set<std::string> used;
    for (const Endpoint *e : endpoints)
        if (e->kind == Kind::Midi) used.insert(keyOf(*e));
    for (auto it = m_outputs.begin(); it != m_outputs.end();) it = used.count(it->first) ? std::next(it) : m_outputs.erase(it);
}

void MidiPorts::listen(const std::vector<Endpoint> &endpoints)
{
    std::map<std::uint64_t, std::string> wanted;
    for (const Endpoint &e : endpoints) wanted.emplace(e.id, keyOf(e));
    std::vector<std::uint64_t> gone;
    for (const auto &[id, input] : m_inputs)
        if (const auto it = wanted.find(id); it == wanted.end() || it->second != input.key) gone.push_back(id);
    for (const auto id : gone) stopListening(id);
    for (const Endpoint &e : endpoints) {
        if (listens(e.id)) continue;
        Input input{keyOf(e), e.isVirtual(), nullptr, std::make_shared<int>()};
        const auto heard = [this, id = e.id, alive = std::weak_ptr<int>(input.alive), post = m_post](const std::uint8_t *data, std::size_t size) {
            midi::Message message;
            if (!midi::parse(data, size, message)) return;
            post([this, id, message, alive] {
                if (alive.expired()) return;
                if (const auto tell = received) tell(id, message); // a copy: who hears it may replace it
            });
        };
        input.port = m_system->input(input.own ? virtualPortName(e, Direction::In) : e.midiPort, input.own, heard, nullptr);
        if (input.port) m_inputs.emplace(e.id, std::move(input));
    }
}

void MidiPorts::stopListening(std::uint64_t endpoint)
{
    if (m_inputs.erase(endpoint) && closed) closed(endpoint);
}

bool MidiPorts::dropUnplugged()
{
    // A port of the machine is known by its name; the application's own are not in the list
    if (std::none_of(m_inputs.begin(), m_inputs.end(), [](const auto &entry) { return !entry.second.own; })) return false;
    const auto names = m_system->inputNames();
    std::vector<std::uint64_t> gone;
    for (const auto &[id, input] : m_inputs)
        if (!input.own && std::find(names.begin(), names.end(), input.port->name()) == names.end()) gone.push_back(id);
    for (const auto id : gone) stopListening(id);
    return !gone.empty();
}

void MidiPorts::clear()
{
    m_inputs.clear();
    m_outputs.clear();
}

} // namespace pxs::core::device
