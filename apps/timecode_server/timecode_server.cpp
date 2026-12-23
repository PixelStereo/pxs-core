#include "timecode_server/timecode_server.h"

#include "common/command_line.h"

#include <pxs/core/midi/ports.h>

namespace pxs::apps {

namespace tc = core::timecode;
using core::Value;
using core::ValueList;

namespace {

constexpr int kPublishMs = 10;
constexpr std::uint64_t kStream = 1, kMidiOutput = 1;

struct Rate {
    tc::TcRate rate;
    const char *key;
};
constexpr Rate kRates[] = {
    {tc::TcRate::Fps24, "24"}, {tc::TcRate::Fps25, "25"}, {tc::TcRate::Fps2997Df, "29.97"}, {tc::TcRate::Fps30, "30"}};

class MidiPort final : public tc::TimecodeRouter::MidiPort {
public:
    core::midi::Output port;
    void send(const std::vector<std::uint8_t> &message) override { port.send(message); }
    bool connected() override { return port.connected(); }
};

} // namespace

std::string Timecode::rateKey(tc::TcRate rate)
{
    for (const Rate &r : kRates)
        if (r.rate == rate) return r.key;
    return {};
}

bool Timecode::rateFrom(const std::string &key, tc::TcRate *out)
{
    for (const Rate &r : kRates)
        if (key == r.key) {
            *out = r.rate;
            return true;
        }
    return false;
}

Timecode::Timecode(core::app::App &app, const Settings &settings)
    : m_app(app), m_settings(settings), m_clock(std::make_shared<tc::TcClock>(settings.now)), m_artnet(app.loop())
{
    m_settings.follow = m_settings.follow || !m_settings.mtcIn.empty() || m_settings.artnetIn;
    m_settings.start.rate = m_settings.rate;
    apply();

    auto &tree = m_app.tree();
    auto &now = tree.add("/timecode");
    now.type = "s";
    now.access = 1;
    now.description = "The timecode now";
    now.get = [this] { return ValueList{Value(text())}; };

    // What is written is taken whole or refused, and never while the time is a master's
    const auto setting = [&](const std::string &path, const char *type, std::function<Value()> get,
                             std::function<bool(const Value &)> set) -> auto & {
        auto &node = tree.add(path);
        node.type = type;
        node.access = 3;
        node.get = [get = std::move(get)] { return ValueList{get()}; };
        node.set = [this, set = std::move(set)](const ValueList &v) {
            if (m_settings.follow || v.empty() || !set(v.front())) return false;
            apply();
            return true;
        };
        return node;
    };
    setting(
        "/timecode/run", "T", [this] { return Value(m_settings.run); },
        [this](const Value &v) {
            m_settings.run = v.truthy();
            return true;
        });
    setting(
        "/timecode/start", "s", [this] { return Value(m_settings.start.toString()); },
        [this](const Value &v) {
            const auto read = tc::Timecode::parse(v.text(), m_settings.rate);
            if (read) m_settings.start = *read;
            return read.has_value();
        });
    auto &rate = setting(
        "/timecode/rate", "s", [this] { return Value(rateKey(m_settings.rate)); },
        [this](const Value &v) {
            if (!rateFrom(v.text(), &m_settings.rate)) return false;
            m_settings.start = tc::Timecode::fromSeconds(m_settings.start.toSeconds(), m_settings.rate); // the same moment
            m_app.tree().changed("/timecode/start");
            return true;
        });
    std::vector<std::string> keys;
    for (const Rate &r : kRates) keys.push_back(r.key);
    rate.setChoices(keys);
    tree.addAction("/timecode/locate", "N", [this](const ValueList &) {
        if (m_settings.follow) return false;
        m_clock->locate();
        return true;
    });

    if (m_settings.mtcSink || !m_settings.mtcOut.empty()) {
        m_router = std::make_unique<tc::TimecodeRouter>(
            tc::TimecodeRouter::AudioFactory(), 48000,
            [](const tc::MidiOutput &output, std::string *error) -> std::shared_ptr<tc::TimecodeRouter::MidiPort> {
                auto port = std::make_shared<MidiPort>();
                return port->port.open(output.port, error) ? port : nullptr;
            });
        if (m_settings.mtcSink) m_router->setTestSink(m_settings.mtcSink);
        tc::TimecodeRouter::Stream stream;
        stream.output = kStream;
        stream.read = [clock = m_clock] { return clock->sent(); };
        stream.routes = {tc::tcroute::midi(kMidiOutput)};
        m_router->configure({stream}, {tc::MidiOutput{kMidiOutput, "Timecode", m_settings.mtcOut}}, {});
    }
    m_timer = m_app.loop().every(kPublishMs, [this] { publish(); });
}

Timecode::~Timecode()
{
    m_app.loop().cancel(m_timer);
}

bool Timecode::openPorts(std::string *error)
{
    if (m_settings.artnetIn) {
        core::net::UdpSocket::Options options;
        options.port = m_settings.artnetIn;
        options.shared = true; // with a lighting program on this machine
        m_artnet.received = [this](const std::uint8_t *data, std::size_t size, const core::net::Address &) {
            const auto packet = tc::artnet::decode(data, size);
            if (packet && !packet->stream) m_clock->received(packet->timecode);
        };
        if (!m_artnet.open(options, error)) return false;
    }
    if (m_settings.mtcIn.empty()) return true;
    m_input = std::make_unique<core::midi::Input>();
    return m_input->open(m_settings.mtcIn, [this](const std::uint8_t *message, std::size_t size) { receive(message, size); }, error);
}

void Timecode::receive(const std::uint8_t *message, std::size_t size)
{
    if (m_decoder.push(message, size) && m_decoder.current()) m_clock->received(*m_decoder.current());
}

void Timecode::apply()
{
    if (m_settings.follow) m_clock->follow();
    else m_clock->generate(m_settings.rate, m_settings.start, m_settings.run);
}

void Timecode::publish()
{
    const tc::Timecode now = m_clock->shown().timecode();
    std::string text = now.toString();
    if (text == m_shown) return;
    m_shown = std::move(text);
    m_app.tree().changed("/timecode");
    if (onTime) onTime(now);
}

const char *const kTimecodeServerUsage = "[--name N] [--osc PORT] [--http PORT] [--local] [--no-announce]\n"
                                         "    [--rate 24|25|29.97|30] [--start HH:MM:SS:FF] [--run] [--seconds S]\n"
                                         "    [--artnet-in PORT]                          (Art-Net's timecode; its port is 6454)\n"
                                         "    [--mtc-out PORT] [--mtc-in PORT]            (built with MIDI)\n";

int timecodeServer(const std::vector<std::string> &list)
{
    core::app::Options options;
    Timecode::Settings settings;
    std::string name = "pxs-headless", start = "00:00:00:00", word;
    double seconds = 0;
    Words words(list);
    while (words.next(word)) {
        if (words.network(word, options)) continue;
        if (word == "--name") name = words.text();
        else if (word == "--run") settings.run = true;
        else if (word == "--start") start = words.text();
        else if (word == "--seconds") seconds = words.seconds();
        else if (word == "--rate") {
            if (!Timecode::rateFrom(words.text(), &settings.rate)) words.wrong();
        } else if (word == "--artnet-in") settings.artnetIn = words.port();
        else if (word == "--mtc-out" && core::midi::available()) settings.mtcOut = words.text();
        else if (word == "--mtc-in" && core::midi::available()) settings.mtcIn = words.text();
        else words.wrong();
    }
    if (!words.ok()) return 2;
    const auto from = tc::Timecode::parse(start, settings.rate);
    if (!from) {
        std::fprintf(stderr, "not a timecode at this rate: %s\n", start.c_str());
        return 2;
    }
    settings.start = *from;

    TimecodeServer server(name, options, settings);
    std::string error;
    if (!server.timecode().openPorts(&error)) {
        std::fprintf(stderr, "%s: %s\n", settings.mtcIn.empty() ? "Art-Net timecode" : settings.mtcIn.c_str(), error.c_str());
        return 1;
    }
    int second = -1;
    server.timecode().onTime = [&](const tc::Timecode &now) { // a line a second
        if (now.s == second) return;
        second = now.s;
        say("timecode " + now.toString());
    };
    return runUntilInterrupted(server.app(), seconds);
}

} // namespace pxs::apps
