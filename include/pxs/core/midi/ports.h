#pragma once
// The MIDI ports of the machine (RtMidi: CoreMIDI, Windows MM, ALSA) and the inputs an application listens to. Ports exist only
// when pxs-core was built with an RtMidi (PXS_CORE_BUILD_RTMIDI, or PXS_CORE_RTMIDI_TARGET naming the application's own):
// without one `available()` is false, the lists are empty and every `open` fails with "built without MIDI". The messages
// themselves (parse, build) are in message.h and need no backend. Names are UTF-8, as the system gives them.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace pxs::core::midi {

bool available();    // built with a MIDI backend
bool virtualPorts(); // ports of its own can be made (macOS, Linux)
// What other software sees of us; before the first port is made (default "pxs")
void setClientName(const std::string &name);
std::vector<std::string> outputNames(); // the ports to send to (not our own virtual ones)
std::vector<std::string> inputNames();  // the ports to receive from (not our own virtual ones)
// One of the virtual ports this application made, as a port list may name it (ALSA appends "client:port" numbers that change
// from one boot to the next, and the client's name)
bool isOwnPort(const std::string &name);

class Output {
public:
    Output();
    ~Output();
    Output(const Output &) = delete;
    Output &operator=(const Output &) = delete;
    bool open(const std::string &name, std::string *error); // empty: the first port
    // A port of its own other software reads from, named so (macOS, Linux; false elsewhere)
    bool openVirtual(const std::string &name, std::string *error);
    void send(const std::vector<std::uint8_t> &message); // from any thread
    // The port is still one of the machine's (a virtual one always is): false once it is unplugged, and it then stays so, even
    // plugged in again. Open it again to send. Of two ports of one name, both say so when one goes: only the one that is
    // left opens again. It looks at the machine's list: not for each message
    bool connected();
    std::string name() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

class Input {
public:
    using Callback = std::function<void(const std::uint8_t *message, std::size_t size)>; // on the port's thread
    Input();
    ~Input();
    Input(const Input &) = delete;
    Input &operator=(const Input &) = delete;
    bool open(const std::string &name, Callback callback, std::string *error); // empty: the first port
    // A port of its own other software sends to, named so (macOS, Linux; false elsewhere)
    bool openVirtual(const std::string &name, Callback callback, std::string *error);
    std::string name() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// A hardware or virtual input shared by the device patches and the interaction listeners.
class SharedInput {
public:
    using Callback = Input::Callback;
    SharedInput();
    ~SharedInput();
    SharedInput(const SharedInput &) = delete;
    SharedInput &operator=(const SharedInput &) = delete;
    // Callbacks run on the port's thread, one lock held: stop(token) returns only once the callback is not running (so what it
    // uses may be destroyed after it), and for that a callback must not call listen() or stop() itself
    int listen(Callback callback); // its token
    void stop(int token);
    std::string name() const;

private:
    friend std::shared_ptr<SharedInput> virtualInput(const std::string &, std::string *);
    friend std::shared_ptr<SharedInput> openInput(const std::string &, std::string *);
    struct Impl;
    std::unique_ptr<Impl> d;
    bool open(const std::string &name, bool virtualPort, std::string *error);
};

// The virtual port of that name, made by the first one who asks and shared by every other (the devices that send on it, the
// timecode's MTC): one port for other software to see. It goes with the last one who holds it. None: it cannot be made (`error`)
std::shared_ptr<Output> virtualOutput(const std::string &name, std::string *error);
std::shared_ptr<SharedInput> virtualInput(const std::string &name, std::string *error);
std::shared_ptr<SharedInput> openInput(const std::string &name, std::string *error); // empty: the first input
std::vector<std::shared_ptr<SharedInput>> openVirtualInputs();                       // the virtual inputs somebody holds

// The machine's inputs and the application's virtual inputs, listened to while wanted. `rescan()` looks again (the owner calls it
// every few seconds, so that a controller plugged in is heard). The callback runs on the port's thread, with the name of the port
// the message came from.
class Listener {
public:
    using Callback = std::function<void(const std::string &port, const std::uint8_t *message, std::size_t size)>;
    Listener();
    ~Listener();
    Listener(const Listener &) = delete;
    Listener &operator=(const Listener &) = delete;
    void setCallback(Callback callback); // any thread
    void setWanted(bool on);             // one owner thread, as rescan()
    bool wanted() const { return m_wanted; }
    std::vector<std::string> open() const; // the ports listened to
    void rescan();

private:
    struct Shared {
        std::mutex mutex;
        Callback callback;
    };
    Input::Callback listener(const std::string &name);
    void stopInputs();
    std::shared_ptr<Shared> m_shared = std::make_shared<Shared>();
    bool m_wanted = false;
    std::vector<std::pair<std::shared_ptr<SharedInput>, int>> m_inputs;
    std::map<std::string, std::pair<std::weak_ptr<SharedInput>, int>> m_virtualInputs;
    std::vector<std::string> m_names, m_tried;
};

} // namespace pxs::core::midi
