#include <pxs/core/midi/ports.h>

#include <algorithm>
#include <cctype>
#include <set>

#ifdef PXS_CORE_HAS_RTMIDI
#include <RtMidi.h>
#endif

namespace pxs::core::midi {
namespace {

// ALSA names its ports "Client:Port 20:0": the numbers change from a boot to the next, the names do not
std::string baseName(std::string port)
{
    const auto digits = [](const std::string &s, std::size_t &i) {
        const std::size_t from = i;
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
        return i > from;
    };
    // a trailing "<spaces><digits>:<digits>"
    for (std::size_t start = 0; start < port.size(); ++start) {
        if (!std::isspace(static_cast<unsigned char>(port[start]))) continue;
        std::size_t i = start;
        while (i < port.size() && std::isspace(static_cast<unsigned char>(port[i]))) ++i;
        if (!digits(port, i) || i >= port.size() || port[i] != ':') continue;
        ++i;
        if (digits(port, i) && i == port.size()) {
            port.erase(start);
            break;
        }
    }
    return port;
}

// The virtual ports this application made, by the name it gave them
std::mutex &ownMutex()
{
    static std::mutex m;
    return m;
}
std::multiset<std::string> &ownNames()
{
    static std::multiset<std::string> names;
    return names;
}
[[maybe_unused]] void addOwn(const std::string &name)
{
    std::lock_guard<std::mutex> lock(ownMutex());
    ownNames().insert(name);
}
[[maybe_unused]] void removeOwn(const std::string &name)
{
    std::lock_guard<std::mutex> lock(ownMutex());
    const auto it = ownNames().find(name);
    if (it != ownNames().end()) ownNames().erase(it);
}

std::mutex &poolMutex()
{
    static std::mutex m;
    return m;
}

// The pool's port of that name, else a new one `open` opens. The lock is never held while a port opens: on macOS RtMidi turns
// the main run loop then, where a queued call or a timer may ask for a port again (or another thread may). Who comes second
// takes the port already pooled, and its own is closed.
template <class Port, class Open>
std::shared_ptr<Port> pooled(std::map<std::string, std::weak_ptr<Port>> &pool, const std::string &name, std::string *error, Open open)
{
    {
        std::lock_guard<std::mutex> lock(poolMutex());
        const auto it = pool.find(name);
        if (it != pool.end())
            if (auto held = it->second.lock()) return held;
    }
    auto port = std::make_shared<Port>(); // before the lock: a port not kept is closed once it is released
    std::string failure;
    const bool opened = open(*port, &failure);
    std::lock_guard<std::mutex> lock(poolMutex());
    auto &entry = pool[name];
    if (auto held = entry.lock()) return held; // even when ours was refused (a port that opens only once)
    if (!opened) {
        pool.erase(name);
        if (error) *error = failure;
        return {};
    }
    entry = port;
    return port;
}

std::map<std::string, std::weak_ptr<SharedInput>> &virtualInputPool()
{
    static std::map<std::string, std::weak_ptr<SharedInput>> pool;
    return pool;
}

} // namespace

// As a port list names it: its name, with ALSA's numbers, or after its client's name ("NyxMap:NyxMap Midi Out 128:0")
bool isOwnPort(const std::string &port)
{
    const std::string base = baseName(port);
    std::lock_guard<std::mutex> lock(ownMutex());
    for (const std::string &own : ownNames())
        if (base == own || (base.size() > own.size() && base.compare(base.size() - own.size(), own.size(), own) == 0 &&
                            base[base.size() - own.size() - 1] == ':'))
            return true;
    return false;
}

#ifdef PXS_CORE_HAS_RTMIDI

namespace {
std::string &clientName()
{
    static std::string name = "pxs"; // the name other software sees
    return name;
}

// Errors are told by the calls' results; RtMidi's warnings (no port…) are not printed
void quiet(RtMidiError::Type, const std::string &, void *)
{
}
// An error a call reports through the callback only (a virtual port: isPortOpen() stays false even when it is made)
void record(RtMidiError::Type t, const std::string &m, void *error)
{
    if (t != RtMidiError::WARNING && t != RtMidiError::DEBUG_WARNING) *static_cast<std::string *>(error) = m;
}

template <class Port> std::unique_ptr<Port> makePort()
{
    auto p = std::make_unique<Port>(RtMidi::UNSPECIFIED, clientName());
    p->setErrorCallback(&quiet);
    return p;
}

// The name of each port, told apart from the others: macOS names two controllers of one model alike, the second is "name 2"
template <class Port> std::vector<std::string> distinctNames(Port &p)
{
    std::vector<std::string> out;
    const unsigned n = p.getPortCount();
    for (unsigned i = 0; i < n; ++i) {
        const std::string name = p.getPortName(i);
        std::string own = name;
        for (int k = 2; !name.empty() && std::find(out.begin(), out.end(), own) != out.end(); ++k) own = name + ' ' + std::to_string(k);
        out.push_back(std::move(own));
    }
    return out;
}

template <class Port> std::vector<std::string> portNames()
{
    std::vector<std::string> out;
    try {
        auto p = makePort<Port>();
        const std::vector<std::string> names = distinctNames(*p);
        for (unsigned i = 0; i < names.size(); ++i) {
            const std::string system = p->getPortName(i);
            if (!system.empty() && system.rfind(clientName() + ':', 0) != 0 && !isOwnPort(system)) out.push_back(names[i]); // not ours
        }
    } catch (const RtMidiError &) {
    }
    return out;
}

// RtMidi ends a Windows port's name with its rank in the list, which changes when another device is plugged in or out
std::string withoutRank(const std::string &port)
{
#if defined(_WIN32) && !defined(RTMIDI_DO_NOT_ENSURE_UNIQUE_PORTNAMES)
    std::size_t end = port.size();
    while (end > 0 && std::isdigit(static_cast<unsigned char>(port[end - 1]))) --end;
    if (end > 1 && end < port.size() && port[end - 1] == ' ') return port.substr(0, end - 1);
#endif
    return port;
}

// The port of that name (empty: the first one; else the same name but its numbers), -1 when there is none
int portIndex(const std::vector<std::string> &names, const std::string &name)
{
    if (names.empty()) return -1;
    if (name.empty()) return 0;
    for (std::size_t i = 0; i < names.size(); ++i)
        if (names[i] == name) return static_cast<int>(i);
    for (std::size_t i = 0; i < names.size(); ++i)
        if (withoutRank(baseName(names[i])) == withoutRank(baseName(name))) return static_cast<int>(i);
    return -1;
}

// The ports the system names so. ALSA's numbers count: new ones, a new port
template <class Port> unsigned portsAlike(Port &p, const std::string &system)
{
    unsigned alike = 0;
    const unsigned n = p.getPortCount();
    for (unsigned i = 0; i < n; ++i)
        if (withoutRank(p.getPortName(i)) == withoutRank(system)) ++alike;
    return alike;
}

// What the user reads: no MIDI system (Linux without the ALSA sequencer), else RtMidi's words
std::string message(const RtMidiError &e)
{
    if (e.getType() == RtMidiError::DRIVER_ERROR) return "no MIDI system on this machine";
    return e.getMessage();
}
} // namespace

bool available()
{
    return true;
}
void setClientName(const std::string &name)
{
    clientName() = name;
}

bool virtualPorts()
{
#if defined(__APPLE__) || defined(__linux__)
    return true;
#else
    return false;
#endif
}
std::vector<std::string> outputNames()
{
    return portNames<RtMidiOut>();
}
std::vector<std::string> inputNames()
{
    return portNames<RtMidiIn>();
}

struct Output::Impl {
    std::mutex sending; // the devices and the timecode's MTC may send on one virtual port from two threads
    std::unique_ptr<RtMidiOut> port;
    std::string name;
    std::string system; // its name as the system says it, which another port may have too
    unsigned alike = 0; // how many ports have that name, itself included: one fewer, and it may be the one that went
    bool own = false;  // a virtual port: its name is ours
    bool gone = false; // unplugged: plugged in again, it is another port
    ~Impl()
    {
        if (own) removeOwn(name);
    }
};

Output::Output() : d(std::make_unique<Impl>())
{
}
Output::~Output() = default;

bool Output::open(const std::string &name, std::string *error)
{
    try {
        d->port = makePort<RtMidiOut>();
        const std::vector<std::string> names = distinctNames(*d->port);
        const int i = portIndex(names, name);
        if (i < 0) {
            if (error) *error = name.empty() ? "no MIDI output" : "MIDI output \"" + name + "\" not found";
            d->port.reset();
            return false;
        }
        d->name = names[static_cast<std::size_t>(i)];
        d->system = d->port->getPortName(static_cast<unsigned>(i));
        d->alike = portsAlike(*d->port, d->system);
        d->gone = false;
        d->port->openPort(static_cast<unsigned>(i), clientName());
        if (!d->port->isPortOpen()) {
            if (error) *error = "MIDI output \"" + d->name + "\" refused";
            d->port.reset();
            return false;
        }
        return true;
    } catch (const RtMidiError &e) {
        if (error) *error = message(e);
        d->port.reset();
        return false;
    }
}

bool Output::openVirtual(const std::string &name, std::string *error)
{
    if (!virtualPorts()) {
        if (error) *error = "no virtual MIDI ports on this system";
        return false;
    }
    try {
        d->port = makePort<RtMidiOut>();
        // RtMidi never counts a virtual port as open (isPortOpen() is about connections to others' ports): a failure
        // is only reported to the error callback
        std::string failed;
        d->port->setErrorCallback(&record, &failed);
        d->port->openVirtualPort(name);
        d->port->setErrorCallback(&quiet);
        if (!failed.empty()) {
            if (error) *error = "cannot make the virtual port \"" + name + "\": " + failed;
            d->port.reset();
            return false;
        }
        d->name = name;
        d->own = true;
        addOwn(name);
        return true;
    } catch (const RtMidiError &e) {
        if (error) *error = message(e);
        d->port.reset();
        return false;
    }
}

void Output::send(const std::vector<std::uint8_t> &msg)
{
    std::lock_guard<std::mutex> lock(d->sending);
    if (!d->port) return;
    try {
        d->port->sendMessage(msg.data(), msg.size());
    } catch (const RtMidiError &) {
    }
}

bool Output::connected()
{
    std::lock_guard<std::mutex> lock(d->sending);
    if (!d->port || d->gone) return false;
    if (d->own) return true;
    try {
        // Two controllers of one model have one name: the system does not say which is unplugged. Both are then opened again, by
        // their names in the list, and the one that is no longer there is refused
        const unsigned alike = portsAlike(*d->port, d->system);
        if (alike >= d->alike && alike > 0) {
            d->alike = alike;
            return true;
        }
    } catch (const RtMidiError &) {
        return true; // the list cannot be read: that says nothing of the port
    }
    d->gone = true;
    return false;
}

std::string Output::name() const
{
    return d->name;
}

struct Input::Impl {
    std::unique_ptr<RtMidiIn> port;
    Callback cb;
    std::string name;
    bool own = false; // a virtual port: its name is ours
    static void received(double, std::vector<unsigned char> *msg, void *self)
    {
        auto *impl = static_cast<Impl *>(self);
        if (msg && !msg->empty() && impl->cb) impl->cb(msg->data(), msg->size());
    }
};

Input::Input() : d(std::make_unique<Impl>())
{
}
Input::~Input()
{
    if (d->port) {
        try {
            d->port->cancelCallback();
            d->port->closePort();
        } catch (const RtMidiError &) {
        }
    }
    if (d->own) removeOwn(d->name);
}

bool Input::open(const std::string &name, Callback cb, std::string *error)
{
    try {
        d->port = makePort<RtMidiIn>();
        const std::vector<std::string> names = distinctNames(*d->port);
        const int i = portIndex(names, name);
        if (i < 0) {
            if (error) *error = name.empty() ? "no MIDI input" : "MIDI input \"" + name + "\" not found";
            d->port.reset();
            return false;
        }
        d->cb = std::move(cb);
        d->port->openPort(static_cast<unsigned>(i), clientName());
        d->port->ignoreTypes(false, false, true); // SysEx (MTC full frames) and time code kept, active sensing not
        d->port->setCallback(&Impl::received, d.get());
        d->name = names[static_cast<std::size_t>(i)];
        return true;
    } catch (const RtMidiError &e) {
        if (error) *error = message(e);
        d->port.reset();
        return false;
    }
}

bool Input::openVirtual(const std::string &name, Callback cb, std::string *error)
{
    if (!virtualPorts()) {
        if (error) *error = "no virtual MIDI ports on this system";
        return false;
    }
    try {
        d->port = makePort<RtMidiIn>();
        std::string failed; // told through the error callback only, as for an output
        d->port->setErrorCallback(&record, &failed);
        d->port->openVirtualPort(name);
        d->port->setErrorCallback(&quiet);
        if (!failed.empty()) {
            if (error) *error = "cannot make the virtual port \"" + name + "\": " + failed;
            d->port.reset();
            return false;
        }
        d->cb = std::move(cb);
        d->port->ignoreTypes(false, false, true);
        d->port->setCallback(&Impl::received, d.get());
        d->name = name;
        d->own = true;
        addOwn(name);
        return true;
    } catch (const RtMidiError &e) {
        if (error) *error = message(e);
        d->port.reset();
        return false;
    }
}

std::string Input::name() const
{
    return d->name;
}

#else // no MIDI backend

bool available()
{
    return false;
}
void setClientName(const std::string &)
{
}
bool virtualPorts()
{
    return false;
}
std::vector<std::string> outputNames()
{
    return {};
}
std::vector<std::string> inputNames()
{
    return {};
}
struct Output::Impl {};
Output::Output() : d(std::make_unique<Impl>())
{
}
Output::~Output() = default;
bool Output::open(const std::string &, std::string *error)
{
    if (error) *error = "built without MIDI";
    return false;
}
bool Output::openVirtual(const std::string &, std::string *error)
{
    if (error) *error = "built without MIDI";
    return false;
}
void Output::send(const std::vector<std::uint8_t> &)
{
}
bool Output::connected()
{
    return false;
}
std::string Output::name() const
{
    return {};
}
struct Input::Impl {};
Input::Input() : d(std::make_unique<Impl>())
{
}
Input::~Input() = default;
bool Input::open(const std::string &, Callback callback, std::string *error)
{
    const Callback released = std::move(callback); // never called: there is no port
    static_cast<void>(released);
    if (error) *error = "built without MIDI";
    return false;
}
bool Input::openVirtual(const std::string &, Callback callback, std::string *error)
{
    const Callback released = std::move(callback); // never called: there is no port
    static_cast<void>(released);
    if (error) *error = "built without MIDI";
    return false;
}
std::string Input::name() const
{
    return {};
}

#endif

// ---- the application's own ports, shared

struct SharedInput::Impl {
    std::mutex listening;
    std::map<int, Callback> listeners;
    int next = 1;
    Input port; // last: closed first, before the listeners go
};

SharedInput::SharedInput() : d(std::make_unique<Impl>())
{
}
SharedInput::~SharedInput() = default;

int SharedInput::listen(Callback cb)
{
    std::lock_guard<std::mutex> lock(d->listening);
    const int token = d->next++;
    d->listeners[token] = std::move(cb);
    return token;
}

void SharedInput::stop(int token)
{
    std::lock_guard<std::mutex> lock(d->listening);
    d->listeners.erase(token);
}

std::string SharedInput::name() const
{
    return d->port.name();
}

bool SharedInput::open(const std::string &name, bool virtualPort, std::string *error)
{
    const auto dispatch = [impl = d.get()](const std::uint8_t *msg, std::size_t len) {
        std::lock_guard<std::mutex> listening(impl->listening);
        for (const auto &listener : impl->listeners) listener.second(msg, len);
    };
    return virtualPort ? d->port.openVirtual(name, dispatch, error) : d->port.open(name, dispatch, error);
}

std::shared_ptr<Output> virtualOutput(const std::string &name, std::string *error)
{
    static std::map<std::string, std::weak_ptr<Output>> pool;
    return pooled(pool, name, error, [&](Output &out, std::string *failure) { return out.openVirtual(name, failure); });
}

std::shared_ptr<SharedInput> virtualInput(const std::string &name, std::string *error)
{
    return pooled(virtualInputPool(), name, error, [&](SharedInput &in, std::string *failure) { return in.open(name, true, failure); });
}

std::shared_ptr<SharedInput> openInput(const std::string &name, std::string *error)
{
    std::string portName = name;
    if (portName.empty()) {
        const auto names = inputNames();
        if (!names.empty()) portName = names.front();
    }
    if (portName.empty() || isOwnPort(portName)) {
        if (error) *error = "No matching hardware MIDI input";
        return {};
    }
    static std::map<std::string, std::weak_ptr<SharedInput>> pool;
    return pooled(pool, portName, error, [&](SharedInput &in, std::string *failure) { return in.open(portName, false, failure); });
}

std::vector<std::shared_ptr<SharedInput>> openVirtualInputs()
{
    std::vector<std::shared_ptr<SharedInput>> inputs;
    std::lock_guard<std::mutex> lock(poolMutex());
    auto &pool = virtualInputPool();
    for (auto it = pool.begin(); it != pool.end();) {
        if (auto input = it->second.lock()) {
            inputs.push_back(std::move(input));
            ++it;
        } else {
            it = pool.erase(it);
        }
    }
    return inputs;
}

// ---- what is listened to

Listener::Listener() = default;

Listener::~Listener()
{
    setCallback({});
    stopInputs();
}

void Listener::setCallback(Callback callback)
{
    std::lock_guard<std::mutex> lock(m_shared->mutex);
    m_shared->callback = std::move(callback);
}

void Listener::stopInputs()
{
    for (const auto &[input, token] : m_inputs) input->stop(token);
    m_inputs.clear();
    for (const auto &[name, subscription] : m_virtualInputs)
        if (auto input = subscription.first.lock()) input->stop(subscription.second);
    m_virtualInputs.clear();
}

void Listener::setWanted(bool on)
{
    if (on == m_wanted) return;
    m_wanted = on;
    if (!on) {
        stopInputs();
        m_names.clear();
        m_tried.clear();
        return;
    }
    rescan();
}

Input::Callback Listener::listener(const std::string &name)
{
    return [shared = m_shared, name](const std::uint8_t *m, std::size_t n) {
        std::lock_guard<std::mutex> lock(shared->mutex);
        if (shared->callback) shared->callback(name, m, n);
    };
}

std::vector<std::string> Listener::open() const
{
    std::vector<std::string> names = m_names;
    for (const auto &[name, subscription] : m_virtualInputs)
        if (!subscription.first.expired()) names.push_back(name);
    return names;
}

namespace {
// A port's name without its number among those of one name ("name 2", or its rank on Windows)
std::string family(const std::string &name)
{
    std::size_t end = name.size();
    while (end > 0 && std::isdigit(static_cast<unsigned char>(name[end - 1]))) --end;
    return end > 1 && end < name.size() && name[end - 1] == ' ' ? name.substr(0, end - 1) : name;
}

// Is it the same port in both lists? Not sure when others share its name: one that goes gives its number to the next
bool stays(const std::string &name, const std::vector<std::string> &before, const std::vector<std::string> &now)
{
    const auto alone = [&, own = family(name)](const std::vector<std::string> &names) {
        return std::count_if(names.begin(), names.end(), [&](const std::string &n) { return family(n) == own; }) == 1;
    };
    return std::find(now.begin(), now.end(), name) != now.end() && alone(before) && alone(now);
}
} // namespace

void Listener::rescan()
{
    if (!m_wanted) return;
    for (auto it = m_virtualInputs.begin(); it != m_virtualInputs.end();) {
        if (it->second.first.expired()) it = m_virtualInputs.erase(it);
        else ++it;
    }
    for (const auto &input : openVirtualInputs()) {
        const auto name = input->name();
        if (!m_virtualInputs.count(name)) m_virtualInputs.emplace(name, std::make_pair(input, input->listen(listener(name))));
    }
    const std::vector<std::string> names = inputNames();
    // A port that failed to open is not tried again every scan, only when the list of devices changes
    if (names == m_tried) return;
    // Those that stay are left open: a controller plugged in makes the others lose nothing
    for (std::size_t i = m_names.size(); i-- > 0;) {
        if (stays(m_names[i], m_tried, names)) continue;
        m_inputs[i].first->stop(m_inputs[i].second);
        m_inputs.erase(m_inputs.begin() + std::ptrdiff_t(i));
        m_names.erase(m_names.begin() + std::ptrdiff_t(i));
    }
    for (const std::string &name : names) {
        if (std::find(m_names.begin(), m_names.end(), name) != m_names.end()) continue;
        auto in = openInput(name, nullptr);
        if (!in) continue;
        const int subscription = in->listen(listener(name));
        m_inputs.emplace_back(std::move(in), subscription);
        m_names.push_back(name);
    }
    m_tried = names;
}

} // namespace pxs::core::midi
