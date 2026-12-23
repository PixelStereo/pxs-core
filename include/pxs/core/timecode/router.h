#pragma once
// Where the timecodes go.
//  - Timecode outputs: named by the user. A clock drives one of them; an output is patched to any number of destinations, and
//    each destination says the protocol: a MIDI output carries MTC, an audio channel LTC, a viewport ATC (in the pictures of its
//    NDI and DeckLink outputs). A destination takes one timecode output.
//  - MIDI outputs and audio channels (the patch): named by the user too, each one given a port or a channel of a device of this
//    machine. A project opened on another machine is patched again there: its routes name the patch, not the hardware.
// TimecodeRouter sends MTC and LTC: a thread of its own reads the clocks and writes the MIDI messages; another opens the audio
// devices, whose callbacks write the LTC. The MIDI ports and the audio devices are the application's (two factories): this file
// opens nothing of the machine. The host reads ATC when producing a video frame.
#include <pxs/core/timecode/timecode.h>

#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>

namespace pxs::core::timecode {

struct MidiOutput {
    std::uint64_t id = 0;
    std::string name;
    std::string port; // a port of this machine, by its name ("": none; kVirtualPort: the application's own, see virtualPortName)
    static constexpr const char *kVirtualPort = "@virtual"; // device::kVirtualMidiPort
    // The virtual output MTC goes to for an output of that name: "Show Midi Out" for "Show Midi"
    static std::string virtualPortName(const std::string &name) { return name + " Out"; }

    bool operator==(const MidiOutput &o) const { return id == o.id && name == o.name && port == o.port; }
};

struct AudioChannelOutput {
    std::uint64_t id = 0;
    std::string name;
    std::string device; // an audio output of this machine, by its name ("": none; kDefaultDevice: the system's)
    int channel = 0;    // from 0 (shown from 1)
    static constexpr const char *kDefaultDevice = "@default";

    bool operator==(const AudioChannelOutput &o) const { return id == o.id && name == o.name && device == o.device && channel == o.channel; }
};

namespace tcroute {
enum class Kind { None, Midi, Audio, Viewport };
std::string make(Kind k, std::uint64_t id); // "midi:12"
Kind kind(const std::string &route);        // None: a route this version does not know
std::uint64_t id(const std::string &route); // 0: none
std::string protocol(Kind k);               // "MTC", "LTC", "ATC"
inline std::string midi(std::uint64_t i) { return make(Kind::Midi, i); }
inline std::string audio(std::uint64_t i) { return make(Kind::Audio, i); }
inline std::string viewport(std::uint64_t i) { return make(Kind::Viewport, i); }
// Keeps the routes that exist and no one else has claimed, in patch order
void claim(std::vector<std::string> &routes, std::set<std::string> &taken, const std::function<bool(const std::string &)> &exists);
} // namespace tcroute

class TimecodeRouter {
public:
    using Reading = std::function<std::optional<TcReading>()>;
    using AtcReading = std::function<std::optional<Timecode>()>;
    using AtcPatch = std::map<std::uint64_t, AtcReading>;

    // One source and its patch. The host supplies clock reads and consumes ATC at video frame time.
    struct Stream {
        std::uint64_t output = 0;
        Reading read;
        AtcReading atc;
        std::vector<std::string> routes;
    };

    class AudioDevice {
    public:
        using Playback = std::function<void(float *interleaved, int frames, int channels)>;
        virtual ~AudioDevice() = default; // waits for its callback to have returned
        virtual bool openPlayback(const std::string &name, Playback cb, std::string *error) = 0; // "": the system's default
        virtual std::string name() const = 0;
        virtual int channels() const = 0;
        // As MidiPort::connected(), on the audio thread
        virtual bool connected() { return true; }
    };
    using AudioFactory = std::function<std::unique_ptr<AudioDevice>()>;

    class MidiPort {
    public:
        virtual ~MidiPort() = default;
        virtual void send(const std::vector<std::uint8_t> &message) = 0;
        // Asked now and then on the MIDI thread: false once it is unplugged. The port is then let go, and opened again when it is back
        virtual bool connected() { return true; }
    };
    // Opens the port of an output (a virtual one when output.port is kVirtualPort). nullptr: `error` says why. Called on the MIDI thread.
    using MidiFactory = std::function<std::shared_ptr<MidiPort>(const MidiOutput &output, std::string *error)>;

    // Either factory may be empty: nothing of that kind is then sent
    TimecodeRouter(AudioFactory audio, int audioRate, MidiFactory midi);
    ~TimecodeRouter();
    TimecodeRouter(const TimecodeRouter &) = delete;
    TimecodeRouter &operator=(const TimecodeRouter &) = delete;

    AtcPatch configure(std::vector<Stream> streams, std::vector<MidiOutput> midi, std::vector<AudioChannelOutput> audio);
    std::string midiStatus(std::uint64_t midiOutput) const;   // "Sending MTC", "Port not found"…
    std::string audioStatus(std::uint64_t audioOutput) const; // "Sending LTC", "Channel 3: the device has 2"…
    // Tests: the MIDI messages for each MIDI output go here instead of its port (none: back to the ports)
    using Sink = std::function<void(std::uint64_t midiOutput, const std::vector<std::uint8_t> &message)>;
    void setTestSink(Sink sink);
    void sendMidi(std::uint64_t output, MtcSender::Message message);

private:
    struct RoutedStream {
        std::uint64_t output = 0;
        Reading read;
        std::vector<std::uint64_t> midi;
        std::vector<std::uint64_t> audio;
    };
    struct Port {
        std::shared_ptr<MidiPort> out;
        std::string error;
        std::int64_t triedAt = -1, checkedAt = -1;
    };
    struct Destination {
        std::uint64_t midi = 0;
        MtcSender mtc;
    };
    struct Running {
        RoutedStream stream;
        std::vector<Destination> dest;
    };
    // LTC: the lanes of an audio device (a channel each), read by its callback
    struct Lane {
        std::uint64_t output = 0, audio = 0;
        int channel = 0;
        Reading read;
        std::shared_ptr<ltc::Generator> gen;
    };
    struct AudioSink {
        std::mutex mutex;
        std::vector<Lane> lanes;
        std::vector<float> mono;
    };
    struct AudioDev {
        std::unique_ptr<AudioDevice> dev;
        std::shared_ptr<AudioSink> sink;
        std::string error;
        std::int64_t triedAt = -1, checkedAt = 0;
    };
    void runMidi();
    void runAudio();
    void reconfigureMidi(const std::vector<RoutedStream> &streams, const std::vector<MidiOutput> &midi, bool testSink);
    void reconfigureAudio(const std::vector<RoutedStream> &streams, const std::vector<AudioChannelOutput> &audio);
    void openPorts(std::int64_t nowMs, bool testSink, std::map<std::uint64_t, std::string> &status);
    void openAudio(std::int64_t nowMs, std::map<std::uint64_t, std::string> &status);
    static std::string portKey(const MidiOutput &m);

    AudioFactory m_audioFactory;
    int m_audioRate;
    MidiFactory m_midiFactory;
    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_stop = false, m_dirtyMidi = false, m_dirtyAudio = false;
    std::vector<RoutedStream> m_streams; // configured (main thread)
    std::vector<MidiOutput> m_midi;
    std::vector<AudioChannelOutput> m_audio;
    Sink m_sink;
    std::vector<std::pair<std::uint64_t, MtcSender::Message>> m_pendingMidi;
    std::map<std::uint64_t, std::string> m_midiStatus, m_audioStatus; // written by the threads

    // The MIDI thread's own
    std::vector<Running> m_running;
    std::map<std::uint64_t, MidiOutput> m_midiNow;
    std::map<std::string, Port> m_ports; // by port key
    bool m_testSink = false;
    std::thread m_thread;
    // The audio thread's own
    std::map<std::uint64_t, AudioChannelOutput> m_audioNow;
    std::map<std::string, AudioDev> m_devices; // by device name
    std::thread m_audioThread;
};

} // namespace pxs::core::timecode
