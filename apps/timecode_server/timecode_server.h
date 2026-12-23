#pragma once
// A timecode on the network: made here or followed from MTC or from Art-Net, published over OSC and OSCQuery, sent on as MTC.
//
//   /timecode         s  read        "HH:MM:SS:FF" (";" before the frames in drop frame)
//   /timecode/rate    s  read/write  24, 25, 29.97, 30
//   /timecode/start   s  read/write  where it starts
//   /timecode/run     T  read/write  runs, or holds where it is
//   /timecode/locate  N  action      back to its start
//
// While it follows, nothing of it can be written: the time is the master's.
#include <pxs/core/app/app.h>
#include <pxs/core/net/udp.h>
#include <pxs/core/timecode/clock.h>
#include <pxs/core/timecode/router.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace pxs::core::midi {
class Input;
}

namespace pxs::apps {

// The timecode of an application: the part that any App can have
class Timecode {
public:
    struct Settings {
        core::timecode::TcRate rate = core::timecode::TcRate::Fps25;
        core::timecode::Timecode start{};
        bool run = false;
        bool follow = false;                            // What comes in is the time: mtcIn, artnetIn, or what receive() is given
        std::string mtcIn, mtcOut;                      // MIDI ports by name; empty: none
        std::uint16_t artnetIn = 0;                     // the UDP port Art-Net's timecode comes on (6454); 0: none
        core::timecode::TcClock::Now now{};             // the clock's own time (a test's); none: the machine's
        core::timecode::TimecodeRouter::Sink mtcSink{}; // MTC goes here rather than to a port (a test)
    };

    Timecode(core::app::App &app, const Settings &settings);
    ~Timecode();
    Timecode(const Timecode &) = delete;
    Timecode &operator=(const Timecode &) = delete;

    bool openPorts(std::string *error); // false: a MIDI port is not there, or the UDP one is another program's
    // MTC heard, from one thread at a time (a port's)
    void receive(const std::uint8_t *message, std::size_t size);
    void publish(); // says the time if it moved: every 10 ms once the App runs

    const core::timecode::TcClock &clock() const { return *m_clock; }
    double seconds() const { return m_clock->shown().timecode().toSeconds(); }
    std::string text() const { return m_clock->shown().timecode().toString(); }
    // What it shows changed
    std::function<void(const core::timecode::Timecode &)> onTime;

    static std::string rateKey(core::timecode::TcRate rate);
    static bool rateFrom(const std::string &key, core::timecode::TcRate *out);

private:
    void apply();
    core::app::App &m_app;
    Settings m_settings;
    std::shared_ptr<core::timecode::TcClock> m_clock; // read by the MIDI threads too
    core::timecode::mtc::Decoder m_decoder;
    core::net::UdpSocket m_artnet;
    std::string m_shown;
    int m_timer = 0;
    std::unique_ptr<core::timecode::TimecodeRouter> m_router;
    std::unique_ptr<core::midi::Input> m_input; // last: its thread stops first
};

class TimecodeServer {
public:
    TimecodeServer(const std::string &name, const core::app::Options &options, const Timecode::Settings &settings)
        : m_app(name, options), m_timecode(m_app, settings)
    {
    }
    core::app::App &app() { return m_app; }
    Timecode &timecode() { return m_timecode; }

private:
    core::app::App m_app;
    Timecode m_timecode;
};

// The program (also `pxs-headless serve`): its status, 2 when the words are wrong
int timecodeServer(const std::vector<std::string> &words);
extern const char *const kTimecodeServerUsage;

} // namespace pxs::apps
