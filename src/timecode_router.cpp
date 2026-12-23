#include <pxs/core/timecode/router.h>

#include <algorithm>
#include <chrono>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <timeapi.h>
#endif

namespace pxs::core::timecode {

namespace tcroute {

namespace {
const char *const kKinds[] = {"", "midi:", "audio:", "viewport:"};
}

std::string make(Kind k, std::uint64_t i) { return kKinds[int(k)] + std::to_string(i); }

Kind kind(const std::string &route)
{
    for (int k = 1; k < 4; ++k)
        if (route.rfind(kKinds[k], 0) == 0) return id(route) ? Kind(k) : Kind::None;
    return Kind::None;
}

std::uint64_t id(const std::string &route)
{
    const std::size_t colon = route.find(':');
    if (colon == std::string::npos) return 0;
    std::uint64_t v = 0;
    for (std::size_t i = colon + 1; i < route.size(); ++i) {
        const char c = route[i];
        if (c < '0' || c > '9') return 0;
        const std::uint64_t digit = std::uint64_t(c - '0');
        if (v > (UINT64_MAX - digit) / 10) return 0;
        v = v * 10 + digit;
    }
    return v;
}

std::string protocol(Kind k)
{
    switch (k) {
    case Kind::Midi: return "MTC";
    case Kind::Audio: return "LTC";
    case Kind::Viewport: return "ATC";
    case Kind::None: break;
    }
    return {};
}

void claim(std::vector<std::string> &routes, std::set<std::string> &taken, const std::function<bool(const std::string &)> &exists)
{
    routes.erase(std::remove_if(routes.begin(), routes.end(),
                                [&](const std::string &route) {
                                    const Kind destination = kind(route);
                                    return destination == Kind::None || route != make(destination, id(route)) || !exists(route) ||
                                           !taken.insert(route).second;
                                }),
                 routes.end());
}

} // namespace tcroute

namespace {
constexpr std::int64_t kRetryMs = 2000; // a port or a device missing or refused: tried again (plugged in later)
constexpr std::int64_t kCheckMs = 500;  // an open port: is it still plugged in
constexpr std::size_t kMaxPendingMidi = 4096;

std::int64_t steadyMs()
{
    return std::int64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
} // namespace

TimecodeRouter::TimecodeRouter(AudioFactory audio, int audioRate, MidiFactory midi)
    : m_audioFactory(std::move(audio)), m_audioRate(audioRate), m_midiFactory(std::move(midi))
{
    m_thread = std::thread([this] { runMidi(); });
    m_audioThread = std::thread([this] { runAudio(); });
}

TimecodeRouter::~TimecodeRouter()
{
    {
        const std::lock_guard<std::mutex> lk(m_mutex);
        m_stop = true;
    }
    m_wake.notify_all();
    m_thread.join();
    m_audioThread.join();
}

TimecodeRouter::AtcPatch TimecodeRouter::configure(std::vector<Stream> streams, std::vector<MidiOutput> midi, std::vector<AudioChannelOutput> audio)
{
    AtcPatch atc;
    std::vector<RoutedStream> routed;
    std::set<std::string> taken;
    for (Stream &source : streams) {
        RoutedStream stream;
        stream.output = source.output;
        stream.read = std::move(source.read);
        tcroute::claim(source.routes, taken, [](const std::string &) { return true; });
        for (const std::string &route : source.routes) {
            const std::uint64_t destination = tcroute::id(route);
            switch (tcroute::kind(route)) {
            case tcroute::Kind::Midi: stream.midi.push_back(destination); break;
            case tcroute::Kind::Audio: stream.audio.push_back(destination); break;
            case tcroute::Kind::Viewport:
                if (source.atc) atc.emplace(destination, source.atc);
                break;
            case tcroute::Kind::None: break;
            }
        }
        routed.push_back(std::move(stream));
    }
    {
        const std::lock_guard<std::mutex> lk(m_mutex);
        m_streams = std::move(routed);
        m_midi = std::move(midi);
        m_audio = std::move(audio);
        m_dirtyMidi = m_dirtyAudio = true;
        m_midiStatus.clear(); // unknown until the threads have taken the new patch (not the old one's)
        m_audioStatus.clear();
    }
    m_wake.notify_all();
    return atc;
}

std::string TimecodeRouter::midiStatus(std::uint64_t midiOutput) const
{
    const std::lock_guard<std::mutex> lk(m_mutex);
    const auto it = m_midiStatus.find(midiOutput);
    return it == m_midiStatus.end() ? std::string() : it->second;
}

std::string TimecodeRouter::audioStatus(std::uint64_t audioOutput) const
{
    const std::lock_guard<std::mutex> lk(m_mutex);
    const auto it = m_audioStatus.find(audioOutput);
    return it == m_audioStatus.end() ? std::string() : it->second;
}

void TimecodeRouter::setTestSink(Sink sink)
{
    {
        const std::lock_guard<std::mutex> lk(m_mutex);
        m_sink = std::move(sink);
        m_dirtyMidi = true; // the ports are closed while it is set
    }
    m_wake.notify_all();
}

std::string TimecodeRouter::portKey(const MidiOutput &m)
{
    if (m.port.empty()) return {};
    if (m.port == MidiOutput::kVirtualPort) return "virtual:" + m.name;
    return "port:" + m.port;
}

void TimecodeRouter::reconfigureMidi(const std::vector<RoutedStream> &streams, const std::vector<MidiOutput> &midi, bool testSink)
{
    m_midiNow.clear();
    for (const MidiOutput &m : midi) m_midiNow[m.id] = m;

    // MTC: the senders kept for the destinations that stay (no full frame sent again), made for the new ones
    std::vector<Running> next;
    for (const RoutedStream &s : streams) {
        Running r;
        const Running *before = nullptr;
        for (const Running &o : m_running)
            if (o.stream.output == s.output) before = &o;
        for (std::uint64_t id : s.midi) {
            if (!m_midiNow.count(id)) continue;
            Destination d;
            d.midi = id;
            if (before)
                for (const Destination &o : before->dest)
                    if (o.midi == id) d = o;
            r.dest.push_back(d);
        }
        r.stream = s;
        if (r.stream.read && !r.dest.empty()) next.push_back(std::move(r));
    }
    m_running = std::move(next);
    if (testSink != m_testSink) { // messages go elsewhere now: a full frame first there
        m_testSink = testSink;
        for (Running &r : m_running)
            for (Destination &d : r.dest) d.mtc = MtcSender();
    }
    // MIDI ports no MIDI output names any more: closed
    for (auto it = m_ports.begin(); it != m_ports.end();) {
        bool used = false;
        for (const auto &[id, m] : m_midiNow) used = used || (!testSink && portKey(m) == it->first);
        it = used ? std::next(it) : m_ports.erase(it);
    }
}

void TimecodeRouter::reconfigureAudio(const std::vector<RoutedStream> &streams, const std::vector<AudioChannelOutput> &audio)
{
    m_audioNow.clear();
    for (const AudioChannelOutput &a : audio) m_audioNow[a.id] = a;

    // LTC: the lanes of each device (one per channel patched to a timecode), generators kept for those that stay
    std::map<std::string, std::vector<Lane>> lanes;
    std::set<std::string> devices;
    for (const auto &[id, a] : m_audioNow)
        if (!a.device.empty() && m_audioFactory) devices.insert(a.device);
    for (const RoutedStream &s : streams) {
        if (!s.read) continue;
        for (std::uint64_t id : s.audio) {
            const auto a = m_audioNow.find(id);
            if (a == m_audioNow.end() || a->second.device.empty() || a->second.channel < 0) continue;
            Lane l;
            l.output = s.output;
            l.audio = id;
            l.channel = a->second.channel;
            l.read = s.read;
            const auto dev = m_devices.find(a->second.device);
            if (dev != m_devices.end() && dev->second.sink) {
                const std::lock_guard<std::mutex> lk(dev->second.sink->mutex);
                for (const Lane &o : dev->second.sink->lanes)
                    if (o.output == l.output && o.audio == l.audio && o.channel == l.channel) l.gen = o.gen;
            }
            if (!l.gen) l.gen = std::make_shared<ltc::Generator>(m_audioRate);
            lanes[a->second.device].push_back(std::move(l));
        }
    }
    for (auto it = m_devices.begin(); it != m_devices.end();)
        it = devices.count(it->first) ? std::next(it) : m_devices.erase(it); // closed: its callback has returned
    for (const std::string &name : devices) {
        AudioDev &d = m_devices[name];
        if (!d.sink) {
            d.sink = std::make_shared<AudioSink>();
            d.sink->mono.resize(8192);
        }
        const std::lock_guard<std::mutex> lk(d.sink->mutex);
        d.sink->lanes = lanes[name];
    }
}

void TimecodeRouter::openPorts(std::int64_t now, bool testSink, std::map<std::uint64_t, std::string> &status)
{
    for (const auto &[id, m] : m_midiNow) {
        if (testSink) {
            status[id] = "Test";
            continue;
        }
        const std::string key = portKey(m);
        if (key.empty() || !m_midiFactory) {
            status[id] = "No port";
            continue;
        }
        Port &p = m_ports[key];
        if (p.out && now - p.checkedAt >= kCheckMs) {
            p.checkedAt = now;
            if (!p.out->connected()) { // unplugged: closed, then opened as one never seen (the status says why it cannot be)
                p.out.reset();
                p.triedAt = -1;
            }
        }
        if (!p.out && (p.triedAt < 0 || now - p.triedAt >= kRetryMs)) {
            p.triedAt = p.checkedAt = now;
            std::string error;
            p.out = m_midiFactory(m, &error);
            if (p.out)
                for (Running &r : m_running) // a port opened (plugged in, made again): its receivers get a full frame first
                    for (Destination &d : r.dest) {
                        const auto dm = m_midiNow.find(d.midi);
                        if (dm != m_midiNow.end() && portKey(dm->second) == key) d.mtc = MtcSender();
                    }
            p.error = p.out ? std::string() : error;
        }
        if (!p.out) {
            status[id] = p.error;
            continue;
        }
        int n = 0;
        for (const Running &r : m_running)
            for (const Destination &d : r.dest) n += d.midi == id;
        status[id] = n ? "Sending MTC" : "Open";
    }
}

void TimecodeRouter::openAudio(std::int64_t now, std::map<std::uint64_t, std::string> &status)
{
    for (auto &[name, d] : m_devices) {
        if (d.dev && now - d.checkedAt >= kCheckMs) {
            d.checkedAt = now;
            if (!d.dev->connected()) {
                d.dev.reset();
                d.triedAt = -1;
            }
        }
        if (d.dev || (d.triedAt >= 0 && now - d.triedAt < kRetryMs)) continue;
        d.triedAt = d.checkedAt = now;
        auto dev = m_audioFactory();
        if (!dev) continue;
        const std::shared_ptr<AudioSink> sink = d.sink;
        std::string error;
        const std::string device = name == AudioChannelOutput::kDefaultDevice ? std::string() : name;
        const bool ok = dev->openPlayback(
            device,
            [sink](float *out, int frames, int channels) {
                const std::lock_guard<std::mutex> lk(sink->mutex); // held by the router only to change the lanes
                if (frames < 0 || sink->mono.size() < std::size_t(frames)) return; // more at once than expected: silence
                for (Lane &l : sink->lanes) {
                    if (l.channel >= channels) continue;
                    l.gen->render(sink->mono.data(), frames, 1, l.read);
                    for (int i = 0; i < frames; ++i)
                        out[std::size_t(i) * std::size_t(channels) + std::size_t(l.channel)] = sink->mono[std::size_t(i)];
                }
            },
            &error);
        if (ok) d.dev = std::move(dev);
        d.error = ok ? std::string() : error;
    }
    for (const auto &[id, a] : m_audioNow) {
        if (a.device.empty() || !m_audioFactory) {
            status[id] = "No device";
            continue;
        }
        const AudioDev &d = m_devices[a.device];
        if (!d.dev) {
            status[id] = d.error;
            continue;
        }
        const int channels = d.dev->channels();
        if (a.channel >= channels) {
            status[id] = "Channel " + std::to_string(a.channel + 1) + ": " + d.dev->name() + " has " + std::to_string(channels);
            continue;
        }
        bool sending = false;
        {
            const std::lock_guard<std::mutex> lk(d.sink->mutex);
            for (const Lane &l : d.sink->lanes) sending = sending || l.audio == id;
        }
        status[id] = sending ? "Sending LTC" : "Open";
    }
}

void TimecodeRouter::sendMidi(std::uint64_t output, MtcSender::Message message)
{
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (m_pendingMidi.size() >= kMaxPendingMidi) return;
        m_pendingMidi.emplace_back(output, std::move(message));
    }
    m_wake.notify_all();
}

// MTC: a thread of its own, stepping each millisecond while a timecode goes to a MIDI output (nothing else may hold it up)
void TimecodeRouter::runMidi()
{
#ifdef _WIN32
    timeBeginPeriod(1); // sleeps of a millisecond (quarter frames come every 8 to 10 ms)
#endif
    Sink sink;
    std::vector<MtcSender::Message> msgs;
    std::map<std::uint64_t, std::string> midiStatus;
    for (;;) {
        std::vector<RoutedStream> streams;
        std::vector<MidiOutput> midi;
        std::vector<std::pair<std::uint64_t, MtcSender::Message>> pending;
        bool changed = false;
        {
            std::unique_lock<std::mutex> lk(m_mutex);
            const auto wakeUp = [this] { return m_stop || m_dirtyMidi || !m_pendingMidi.empty(); };
            // Each millisecond while sending; otherwise now and then, to open a port plugged in since
            m_wake.wait_for(lk, m_running.empty() ? std::chrono::milliseconds(500) : std::chrono::milliseconds(1), wakeUp);
            if (m_stop) break;
            if (m_dirtyMidi) {
                streams = m_streams;
                midi = m_midi;
                m_dirtyMidi = false;
                changed = true;
            }
            sink = m_sink;
            pending.swap(m_pendingMidi);
        }
        const std::int64_t now = steadyMs();
        if (changed) reconfigureMidi(streams, midi, bool(sink));

        std::map<std::uint64_t, std::string> ms;
        openPorts(now, bool(sink), ms);
        for (const auto &[id, message] : pending) {
            const auto output = m_midiNow.find(id);
            if (output == m_midiNow.end()) continue;
            if (sink) {
                sink(id, message);
                continue;
            }
            const auto port = m_ports.find(portKey(output->second));
            if (port != m_ports.end() && port->second.out) port->second.out->send(message);
        }

        for (Running &r : m_running) {
            const std::optional<TcReading> reading = r.stream.read();
            for (Destination &d : r.dest) {
                msgs.clear();
                d.mtc.step(reading, msgs);
                if (sink) {
                    for (const auto &msg : msgs) sink(d.midi, msg);
                    continue;
                }
                const auto m = m_midiNow.find(d.midi);
                if (m == m_midiNow.end()) continue;
                const auto p = m_ports.find(portKey(m->second));
                if (p == m_ports.end() || !p->second.out) continue;
                for (const auto &msg : msgs) p->second.out->send(msg);
            }
        }
        if (changed || ms != midiStatus) {
            const std::lock_guard<std::mutex> lk(m_mutex);
            if (!m_dirtyMidi) { // not when a newer patch came meanwhile: its own is told next time
                midiStatus = ms;
                m_midiStatus = ms;
            }
        }
    }
    m_ports.clear(); // closed on this thread, as they were opened
    m_running.clear();
#ifdef _WIN32
    timeEndPeriod(1);
#endif
}

// LTC: the audio devices opened, closed and given their lanes on a thread of their own (opening one can take seconds:
// the audio system looks for its devices); their callbacks write the LTC
void TimecodeRouter::runAudio()
{
    std::map<std::uint64_t, std::string> audioStatus;
    for (;;) {
        std::vector<RoutedStream> streams;
        std::vector<AudioChannelOutput> audio;
        bool changed = false;
        {
            std::unique_lock<std::mutex> lk(m_mutex);
            const auto wakeUp = [this] { return m_stop || m_dirtyAudio; };
            m_wake.wait_for(lk, std::chrono::milliseconds(500), wakeUp); // now and then: a device plugged in since
            if (m_stop) break;
            if (m_dirtyAudio) {
                streams = m_streams;
                audio = m_audio;
                m_dirtyAudio = false;
                changed = true;
            }
        }
        if (changed) reconfigureAudio(streams, audio);
        std::map<std::uint64_t, std::string> as;
        openAudio(steadyMs(), as);
        if (changed || as != audioStatus) {
            const std::lock_guard<std::mutex> lk(m_mutex);
            if (!m_dirtyAudio) {
                audioStatus = as;
                m_audioStatus = as;
            }
        }
    }
    m_devices.clear(); // stopped: their callbacks have returned
}

} // namespace pxs::core::timecode
