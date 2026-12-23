#pragma once
// An application on pxs-core in a few lines: declare what it has (numbers, switches, texts, actions), animate it, keep presets, save the
// project, and run. It is on the network (OSC, OSCQuery, mDNS) the moment it runs, like every Pixel Stereo application.
//
//   app::App app("Lights");
//   auto &level = app.number("/mix/level", 0.5, 0, 1);   // a parameter: range, default, on the network
//   app.oscillate("/mix/level", 4, 0.2, 0.8);            // an animation of it: a sine, 4 s a turn
//   app.map(interaction::fromController(7), "/mix/level"); // or a MIDI controller, an OSC address, through filters
//   level.onChange([](double v) { /* the light */ });
//   return app.run();                                    // until SIGINT, or stop()
//
// It composes what pxs-core already is (the tree, the animations, the interactions and the presets of its parameters, the sockets) and adds only the
// order of a frame. The escape hatches (`tree()`, `loop()`) are the real objects: what is not here is done with them.
//
// One thread: the App, what it holds and every handle it gave belong to the thread that made the App, and `run()` runs on it. Another
// thread asks for something with `post()`, which runs it there.
#include <pxs/core/animation/registry.h>
#include <pxs/core/interaction/bridge.h>
#include <pxs/core/net/loop.h>
#include <pxs/core/net/server.h>
#include <pxs/core/net/udp.h>
#include <pxs/core/timeline/timeline.h>
#include <pxs/core/tree/model.h>
#include <pxs/core/tree/preset.h>
#include <pxs/core/tree/preset_library.h>
#include <pxs/core/frame_clock.h>
#include <pxs/core/feed/deferred.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::core::app {

class App;

// What a declared parameter is for its application: its value, kept here, and what to do when it changes (from the network, a preset,
// an animation or the code). Assigning writes through the tree, so the network is told and the range is held.
template<class T>
class Handle
{
public:
    T value() const { return m_value; }
    operator T() const { return m_value; } // NOLINT: reads as the value it is
    Handle &operator=(const T &v)
    {
        set(v);
        return *this;
    }
    bool set(const T &v); // false: refused (locked, outside what it takes)
    // Called with the new value each time it changes, whoever changed it
    Handle &onChange(std::function<void(const T &)> f)
    {
        m_changed.push_back(std::move(f));
        return *this;
    }
    const std::string &path() const { return m_path; }

private:
    friend class App;
    Handle(App &app, std::string path, T value) : m_app(app), m_path(std::move(path)), m_value(std::move(value)) {}
    void store(const T &v); // the tree wrote it: keep it, tell the application
    App &m_app;
    std::string m_path;
    T m_value;
    std::vector<std::function<void(const T &)>> m_changed;
};

using Number = Handle<double>;
using Switch = Handle<bool>;
using Text = Handle<std::string>;

struct Options {
    std::uint16_t oscPort = 0, httpPort = 0; // 0: any free port (a taken one falls back to a free one)
    bool announce = true;                    // say so on the network (mDNS)
    bool localOnly = false;                  // loopback only, nothing announced
    double frameRate = 60;                   // frames a second: animations and fades move on at this rate
};

class App
{
public:
    explicit App(std::string name, Options options = {});
    ~App();
    App(const App &) = delete;
    App &operator=(const App &) = delete;

    // ---- declare. Each returns the handle, which lives as long as the App. A path is OSC's: "/mix/level"; the containers are made.
    Number &number(const std::string &path, double value, double min, double max);
    Switch &toggle(const std::string &path, bool value);
    Text &text(const std::string &path, const std::string &value);
    // Something to do, with no value of its own (a button): a preset can hold it, a client can send it
    void action(const std::string &path, std::function<void()> run);

    // ---- animate (by address; the parameter must be a number)
    // A wave between `low` and `high`, one turn every `seconds`; starts at once, endless. False: no such number.
    bool oscillate(const std::string &path, double seconds, double low, double high, timeline::Wave wave = timeline::Wave::Sine);
    // From `from` to `to` over `seconds`, once (or looping); starts at once
    bool ramp(const std::string &path, double from, double to, double seconds, bool loop = false);
    // Any animation of that parameter (a track with keys, a point, a colour…): pxs-core's own model
    bool animate(const std::string &path, animation::Animation animation);
    bool stopAnimation(const std::string &path);

    // ---- interactions: what drives the parameters from outside (OSC, MIDI, a key, another parameter), through filters, or does actions.
    // OSC comes from the service. MIDI is given by midi(), a key by interactions().feed(). They are kept with the project.
    // Adds that interaction with this parameter, colour, point or action as its target. Its id; 0: no such address, or too many of them
    std::uint64_t map(interaction::Interaction source, const std::string &path);
    // The runner behind them: the list, the groups, the graph, the learning, the levels shown
    interaction::Runner &interactions() { return m_interactions; }
    const interaction::Runner &interactions() const { return m_interactions; }
    // A MIDI message heard on that port, from any thread (a port's callback). The ports are the application's: stop them before the App goes
    void midi(const std::string &port, const std::uint8_t *message, std::size_t size);

    // ---- presets: the values (and the animations) of the declared parameters, named, kept with the project
    // Keeps the values now under this name; a preset of that name is replaced (its id, its fade and its lock stay). False: that preset is locked.
    // `only`: these addresses (a show whose master is not part of its presets); none: every parameter
    bool store(const std::string &name, const std::vector<std::string> &only = {});
    // Recalls it over `fade` seconds (0: at once). False: no such preset.
    // Recalls and project loads requested from a frame callback commit at the end of the frame.
    bool recall(const std::string &name, double fade = 0);
    // A preset that is not of the library, or with times of its own (a cue's): over them, at once when it has none
    void recall(tree::Preset preset);
    void finishFades(); // every fade and delay on its way, at its end now
    // False: no such preset, or it is locked
    bool forget(const std::string &name);
    // Their names, in the order of the library
    std::vector<std::string> presets() const;
    // The library behind them: ordered, with scopes and locks. What an editor (a PresetView) lists and edits is this.
    tree::PresetLibrary &library() { return m_library; }
    const tree::PresetLibrary &library() const { return m_library; }

    // ---- the project: every value, animation, interaction and preset as JSON text, and back. All or nothing on load; it takes the place of
    // everything (a project without interactions or presets has none).
    static constexpr std::size_t kMaxProjectBytes = std::size_t{256} << 20; // of its text: a longer one is neither saved nor read
    std::string toJson() const;
    bool load(std::string_view json);
    // Standalone scalar projects. Native actions and custom nodes need the application's own declarations + open().
    static std::unique_ptr<App> fromProject(const std::string &file, std::string name, Options options = {});
    bool save(const std::string &file) const;
    bool open(const std::string &file);

    // ---- run
    // The network and the frames, on the calling thread, until stop(). Returns 0, or 1 when the service could not start.
    int run();
    // The same in pieces, for an application that has a loop of its own (a toolkit's): start() opens the network (false: it could not),
    // pump() does what is ready now and the frames due, waiting `maxWaitMs` at most, and shutdown() closes it. Call them on the thread
    // that made the App. run() is start(), pump() until stop(), shutdown().
    bool start();
    void pump(int maxWaitMs = 0);
    // For a host with a loop of its own: what to sleep on. The host watches these sockets (and the clock below), and calls pump() when
    // one is ready or the time has come; it never polls. The cadence of the frames is the App's (Options::frameRate), the host only lends
    // the wait. `onChange` tells, on the App's thread, that the sockets or the time may have changed: note it, look again after pump().
    std::vector<net::Loop::Interest> waitingOn() const { return m_loop.interest(); }
    int nextDueMs() const { return m_loop.nextDueMs(); } // -1: nothing is due
    void onChange(std::function<void()> changed) { m_loop.onChange(std::move(changed)); }
    void shutdown();
    void stop(); // from any thread, or a signal handler
    // From another thread: runs `task` on the App's thread (false: the queue is full or the App is gone)
    bool post(std::function<void()> task);
    // One frame by hand (a test, an application with its own loop): animations, fades and interactions move on by `seconds`
    void step(double seconds);

    // ---- what it is made of
    tree::Tree &tree() { return m_tree; }
    net::Loop &loop() { return m_loop; }
    animation::Registry &animations() { return m_animations; }
    net::OscService &service() { return m_service; }
    std::uint16_t oscPort() const { return m_service.oscPort(); }
    std::uint16_t httpPort() const { return m_service.httpPort(); }

private:
    template<class T> friend class Handle;
    bool write(const std::string &path, const Value &v);
    void recallNow(tree::Preset preset, bool fades);

    void wakeFrame();
    void wakeFrameFromAnyThread();
    void sendOsc(const std::string &destination, const osc::Message &message);
    std::atomic<bool> m_waking{false};
    int m_frame = 0; // the loop's timer of the frames, while something moves; 0: none
    FrameClock m_clock;
    Options m_options;
    net::Loop m_loop; // first: the tree belongs to the thread that made it
    tree::Tree m_tree;
    Deferred m_edits; // callbacks may recall a preset or replace the project during a frame
    tree::PresetPlayback m_playback;
    animation::TreeSink m_sink;
    animation::Registry m_animations;
    interaction::TreeHost m_host;
    interaction::Runner m_interactions;
    net::OscService m_service;
    net::UdpSocket m_out; // what the interactions send
    std::deque<Number> m_numbers;
    std::deque<Switch> m_switches;
    std::deque<Text> m_texts;
    tree::PresetLibrary m_library;
};

} // namespace pxs::core::app
