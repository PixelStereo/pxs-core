#pragma once
// The server of a controls page without its sockets: what an application starts so that a phone, a tablet, a browser or one of its own
// windows can lay out and play its controls, live both ways. The hub reads what a connection sends (HTTP, then the WebSocket of the same
// port), says what the controls page needs to be told, and asks the application, through a Backend, for the controls and what is set on
// them. The transport is the application's: it opens a connection, hands over the bytes it reads, writes what drain() gives it, and calls
// tick() every 50 ms and stepPhysics() every 16 ms while physicsActive(). Time is given, never read: the same calls give the same bytes.
//
// What it is, and is not: it moves the controls the application gives it and nothing else. It asks a code (the "PIN": 4 to 32 letters or
// digits, chosen by the operator, or none), compared in constant time; an address that gets it wrong eight times is refused for a minute.
// A WebSocket is accepted only from the page this hub served (same origin). With no PIN, that page has also to have been reached by an
// address or a name of this network (one word, .local, .localhost): another name can be pointed here by its owner. No encryption: the PIN and the values cross the network in
// clear, as OSC does.
//
// Protocol (text frames, JSON), for those who want their own client:
//   GET /       the application's own front page when it has one (Delegate::servePage), else /control
//   GET /info          {"pin":true|false}: whether a code is asked
//   GET /ws?pin=<PIN>  upgrade to a WebSocket (no pin= when none is asked)
//   hub -> {"t":"controls","title":..,"show":true|false,"list":[Control::wireJson()…],…}   at connection, and when a control is added, removed or shaped
//   hub -> {"t":"values","v":{"<id>":<number>|[numbers]|"words"}}                          what changed
//   client -> {"t":"set","id":"<id>","v":<number>}   {"t":"color","id":..,"rgb":[r,g,b]}   {"t":"point","id":..,"xy":[x,y]}   {"t":"text","id":..,"v":".."}
//             {"t":"points","id":..,"v":[x1,y1,x2,y2…]}   {"t":"multi","id":..,"v":[…]}   {"t":"adsr","id":..,"v":[a,d,s,r]}
//   client -> {"t":"physicsWidget","id":"..","key":"friction"}   a slider for a physics setting of that control (a ball: "2.friction")
//   client -> {"t":"reset","id":".."}   the control's reset button
//   client -> {"t":"undo"} / {"t":"redo"}   the page's last change, back and forth (Backend::restore)
//   client -> {"t":"watch","id":".."}   the filters of this tile are watched (0: none)   hub -> {"t":"stages","id":..,"in":x,"v":[..]}
//   client -> {"t":"rel","id":"...","i":ball}   the hand let go of a control: its physics takes over
//   client -> {"t":"hb","ids":["..",".."]}   every second, the controls a hand holds: one that rests is not let go (after 4 s without a word, it is, a button too)
//   client -> {"t":"layout","items":{"<id>":{"x","y","w","h"}}}   {"t":"edit","id":..,"props":{…}} (Control::applyProps)   {"t":"remove","id":..}
//   client -> {"t":"remove","ids":["..",".."]}   several at once (one step of undo)
//   client -> {"t":"copy","ids":[..]} / {"t":"cut","ids":[..]} / {"t":"paste","page":"<id>"}   the clipboard is the hub's, for every client
//   client <-> {"t":"showPage","id":".."} / hub -> {"t":"page","id":".."}   with setSharedPage: the current page, the same for every client
// An application adds its own pages and messages through the Delegate.
#include <pxs/core/controls/control.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace pxs::core::controls {

// What the hub asks of the application: its controls, as they are now, and what the page sets. Every setter says whether something changed.
// Called on the thread that calls the hub: an application with another thread guards its own state. It is there until the last client is
// closed (Hub::closed, Hub::reset): the buttons a client was pressing are let go then.
class Backend {
public:
    virtual ~Backend() = default;
    virtual std::vector<Control> controls() const = 0; // with their values as they are now
    virtual std::optional<Control> control(std::uint64_t id) const = 0;
    virtual std::uint64_t revision() const = 0; // changes with the list or a definition, not with a value
    virtual std::string title() const = 0;
    virtual bool setValue(std::uint64_t id, double value) = 0;
    virtual bool setPoint(std::uint64_t id, double x, double y) = 0;
    virtual bool setPoints(std::uint64_t id, const std::vector<double> &xy) = 0;
    virtual bool setMulti(std::uint64_t id, const std::vector<double> &values) = 0;
    virtual bool setAdsr(std::uint64_t id, const std::array<double, 4> &values) = 0;
    virtual bool setColor(std::uint64_t id, double r, double g, double b) = 0;
    virtual bool setText(std::uint64_t id, const std::string &words)
    {
        return static_cast<void>(id), static_cast<void>(words), false;
    } // a Text control's words
    virtual bool setLayouts(const std::unordered_map<std::uint64_t, std::array<int, 4>> &places) = 0; // id -> x, y, w, h
    virtual bool update(std::uint64_t id, const Control &changed) = 0; // a control's settings changed on the page
    virtual bool remove(std::uint64_t id) = 0;
    virtual std::uint64_t add(const Control &control)
    {
        return static_cast<void>(control), 0;
    } // a control made on the page: its id, 0: not added
    // The value after each filter of a tile, as it is now (the page watches the tile whose inspector is open). None: no filter, or nothing set yet
    virtual std::optional<FilterTrace> filterTrace(std::uint64_t id) const { return static_cast<void>(id), std::nullopt; }
    virtual bool reset(std::uint64_t id)
    {
        return static_cast<void>(id), false;
    } // the reset button: the parameters it shows go back to their defaults
    // The whole list as it was (undo, redo): its controls, their places and settings. False: this application does not undo the page
    virtual bool restore(const std::vector<Control> &controls) { return static_cast<void>(controls), false; }
};

using ClientId = std::uint64_t; // 0: none

// What an application adds to the hub: another page, another message of a client, what to do every 50 ms, and what happened
class Delegate {
public:
    virtual ~Delegate() = default;
    virtual bool hasShowPage() const { return false; } // the application serves a /show page: the controls page links to it
    // Another page of the application (true: served as `html` under `csp`)
    virtual bool servePage(const std::string &path, std::string *html, std::string *csp)
    {
        return static_cast<void>(path), static_cast<void>(html), static_cast<void>(csp), false;
    }
    // Any message of a client, before the hub reads it (true: taken, the hub does nothing with it): for an application that has its own
    // physics, history or clipboard
    virtual bool takes(ClientId client, const std::string &type, const std::string &json)
    {
        return static_cast<void>(client), static_cast<void>(type), static_cast<void>(json), false;
    }
    // Another message of a client (true: taken); `json` is the whole message
    virtual bool message(ClientId client, const std::string &type, const std::string &json)
    {
        return static_cast<void>(client), static_cast<void>(type), static_cast<void>(json), false;
    }
    virtual void tick() {} // every 50 ms before the controls, while a WebSocket is open
    virtual void clientGone(ClientId client) { static_cast<void>(client); }
    virtual void clientsChanged(int count) { static_cast<void>(count); } // the WebSockets open
    virtual void layoutEdited() {} // a client laid the page out, set a tile or removed a control: the application is modified
    virtual void controlMoved() {} // a control was set from a client
    virtual void pageShown(std::uint64_t id) { static_cast<void>(id); } // the current page changed (a client chose it, or setCurrentPage)
};

// What the hub has to say to a connection, in order: bytes to write, then (close) the connection to close once they are written
struct Out {
    ClientId client = 0;
    std::vector<std::uint8_t> bytes;
    bool close = false;
};

class Hub {
public:
    static constexpr int kMaxClients = 16;                           // WebSockets, unless setMaxClients
    static constexpr std::size_t kMaxHeader = 16384;                 // the head of a request
    static constexpr int kMaxFailures = 8;                           // wrong codes from one address before it is refused…
    static constexpr std::int64_t kLockMs = 60'000;                  // …for this long
    static constexpr std::size_t kMaxBacklog = std::size_t{1} << 20; // what a client may be behind before the transport drops it

    explicit Hub(Backend *backend = nullptr, Delegate *delegate = nullptr);
    ~Hub();
    Hub(const Hub &) = delete;
    Hub &operator=(const Hub &) = delete;
    void setBackend(Backend *backend); // for an application that makes its backend after the hub

    // A code of 4 to 32 letters or digits ("": none asked). False: it is not one, nothing changed
    bool setPin(const std::string &pin);
    static std::string makePin(int digits = 6); // random digits, 5 to 12
    static bool pinValid(const std::string &pin);
    // The page served at /control and its Content-Security-Policy (the page's script and style are the only code it allows)
    void setPage(std::string html, std::string csp, bool frameable = false);
    // The size {w, h} in grid cells a control is given when it has no place yet, by widget (the text of a JSON object {"vfader":[2,5],…})
    void setDefaultSizes(const std::string &json);
    void setNameParts(int parts); // how many words of an address a tile shows as its name: 1 to 4
    void setPageOptions(const std::string &inspector,
                        const std::string &physicsWidget); // "always"|"onDemand"; the widget of a physics setting
    void setName(std::string name);                        // what the status calls it ("Remote")
    void setMaxFrame(std::uint64_t bytes);                 // the largest message a client may send (4 KB: a control's settings)
    void setIdleTimeout(int ms);                           // a connection that has not become a WebSocket by then is dropped
    void setMaxClients(int count);                         // the WebSockets open at once
    // A WebSocket that has said nothing for so long is asked whether it is there, and dropped after as long again: a phone that left the
    // network does not say so. 0 (as it is made): never
    void setPingInterval(int ms);
    // One current page for every client (off: each client has its own). The page is a top-level Group's id
    void setSharedPage(bool on);
    bool sharedPage() const;
    std::uint64_t currentPage() const;
    void setCurrentPage(std::uint64_t id);

    // ---- the transport
    // A connection accepted from `peer` (its address, for the lock on wrong codes). 0: no room, close it
    ClientId open(const std::string &peer, std::int64_t nowMs);
    void receive(ClientId client, const std::uint8_t *data, std::size_t size, std::int64_t nowMs);
    void closed(ClientId client); // the transport lost it: the buttons it was pressing go back to 0
    // The transport stops: every connection is forgotten (clientGone for each), as are the wrong codes counted and what the physics was
    // doing. What was said and not drained is dropped. The settings stay
    void reset();
    std::vector<Out> drain();      // what to write, in order; call after every call above and below
    void tick(std::int64_t nowMs); // every 50 ms: the controls and what changed to each client, and the connections that said nothing
    bool physicsActive() const;
    void stepPhysics(std::int64_t nowMs); // every 16 ms while physicsActive()

    // ---- for an application's own messages
    int clientCount() const;
    std::vector<ClientId> websockets() const;
    void sendText(ClientId client, const std::string &json);
    void leaveControls(ClientId client); // this client has pages of its own: neither the controls nor the current page are pushed to it
    // Before a change of the page: what undo goes back to (the same `what` in a row: one step)
    void checkpoint(const std::string &what = std::string());
    bool undo();
    bool redo();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pxs::core::controls
