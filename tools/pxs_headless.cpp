// An application without a user interface, on pxs-core alone: serves a tree with a timecode over OSCQuery, and consumes the
// trees of others.
//
//   pxs-headless serve [--name N] [--osc PORT] [--http PORT] [--local] [--no-announce]
//                      [--rate 24|25|29.97|30] [--start HH:MM:SS:FF] [--run] [--seconds S]
//                      [--mtc-out PORT] [--mtc-in PORT]            (with PXS_CORE_BUILD_RTMIDI)
//   pxs-headless discover [--seconds S]
//   pxs-headless browse HOST PORT [--listen PATH]... [--set PATH VALUE]... [--seconds S]
#include <pxs/core/net/client.h>
#include <pxs/core/net/discovery.h>
#include <pxs/core/net/server.h>
#include <pxs/core/timecode/clock.h>
#include <pxs/core/timecode/router.h>
#include <pxs/core/tree/tree.h>

#ifdef PXS_HEADLESS_MIDI
#include <RtMidi.h>
#endif

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace pxs::core;
namespace tc = pxs::core::timecode;

namespace {

net::Loop *gLoop = nullptr;
void interrupted(int) { gLoop->stop(); } // Loop::stop may be called from a signal handler

int usage()
{
    std::fprintf(stderr, "usage: pxs-headless serve [--name N] [--osc PORT] [--http PORT] [--local] [--no-announce]\n"
                         "                          [--rate 24|25|29.97|30] [--start HH:MM:SS:FF] [--run] [--seconds S]\n"
#ifdef PXS_HEADLESS_MIDI
                         "                          [--mtc-out PORT] [--mtc-in PORT]\n"
#endif
                         "       pxs-headless discover [--seconds S]\n"
                         "       pxs-headless browse HOST PORT [--listen PATH]... [--set PATH VALUE]... [--seconds S]\n");
    return 2;
}

void say(const std::string &text) { std::printf("%s\n", text.c_str()); }

void runFor(net::Loop &loop, double seconds)
{
    if (seconds > 0) loop.after(int(seconds * 1000), [&loop] { loop.stop(); });
    loop.run();
}

bool rateFrom(const std::string &s, tc::TcRate &out)
{
    if (s == "24") out = tc::TcRate::Fps24;
    else if (s == "25") out = tc::TcRate::Fps25;
    else if (s == "29.97") out = tc::TcRate::Fps2997Df;
    else if (s == "30") out = tc::TcRate::Fps30;
    else return false;
    return true;
}

#ifdef PXS_HEADLESS_MIDI
class RtPort : public tc::TimecodeRouter::MidiPort {
public:
    RtMidiOut out;
    void send(const std::vector<std::uint8_t> &message) override
    {
        try {
            out.sendMessage(message.data(), message.size());
        } catch (const RtMidiError &) {
        }
    }
};

template <class Port> bool openPort(Port &port, const std::string &name)
{
    for (unsigned i = 0; i < port.getPortCount(); ++i)
        if (port.getPortName(i) == name) {
            port.openPort(i);
            return true;
        }
    return false;
}
#endif

int serve(const std::vector<std::string> &args)
{
    net::ServiceOptions options;
    std::string name = "pxs-headless", start = "00:00:00:00", mtcOut, mtcIn;
    tc::TcRate rate = tc::TcRate::Fps25;
    bool run = false;
    double seconds = 0;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string &a = args[i];
        const auto next = [&] { return i + 1 < args.size() ? args[++i] : std::string(); };
        if (a == "--name") name = next();
        else if (a == "--osc") options.oscPort = std::uint16_t(std::atoi(next().c_str()));
        else if (a == "--http") options.httpPort = std::uint16_t(std::atoi(next().c_str()));
        else if (a == "--local") options.localOnly = true;
        else if (a == "--no-announce") options.announce = false;
        else if (a == "--run") run = true;
        else if (a == "--start") start = next();
        else if (a == "--seconds") seconds = std::atof(next().c_str());
        else if (a == "--rate") {
            if (!rateFrom(next(), rate)) return usage();
        }
#ifdef PXS_HEADLESS_MIDI
        else if (a == "--mtc-out") mtcOut = next();
        else if (a == "--mtc-in") mtcIn = next();
#endif
        else return usage();
    }
    auto from = tc::Timecode::parse(start, rate);
    if (!from) {
        std::fprintf(stderr, "not a timecode at this rate: %s\n", start.c_str());
        return 2;
    }

    net::Loop loop;
    auto clock = std::make_shared<tc::TcClock>();
    const bool follows = !mtcIn.empty();
    const auto apply = [&] {
        if (follows) clock->follow();
        else clock->generate(rate, *from, run);
    };
    apply();

    tree::Tree tree;
    tree::Node &now = tree.add("/timecode");
    now.type = "s";
    now.access = 1;
    now.description = "The timecode now";
    now.get = [clock] { return ValueList{Value(clock->shown().timecode().toString())}; };
    tree::Node &running = tree.add("/timecode/run");
    running.type = "T";
    running.access = 3;
    running.get = [&run] { return ValueList{Value(run)}; };
    running.set = [&](const ValueList &v) {
        if (follows || v.empty()) return false;
        run = v[0].truthy();
        apply();
        tree.changed("/timecode/run");
        return true;
    };
    tree::Node &starts = tree.add("/timecode/start");
    starts.type = "s";
    starts.access = 3;
    starts.get = [&] { return ValueList{Value(from->toString())}; };
    starts.set = [&](const ValueList &v) {
        const auto read = v.empty() ? std::nullopt : tc::Timecode::parse(v[0].text(), rate);
        if (follows || !read) return false;
        from = read;
        apply();
        tree.changed("/timecode/start");
        return true;
    };
    tree.addAction("/timecode/locate", "N", [clock](const ValueList &) {
        clock->locate();
        return true;
    });

    net::OscService server(loop, tree, name);
    server.log = say;
    if (!server.start(options)) return 1;

#ifdef PXS_HEADLESS_MIDI
    std::unique_ptr<RtMidiIn> input;
    tc::mtc::Decoder decoder;
    if (follows) {
        input = std::make_unique<RtMidiIn>();
        input->ignoreTypes(false, false, true); // SysEx (full frames) and quarter frames wanted
        struct Context {
            tc::mtc::Decoder *decoder;
            tc::TcClock *clock;
        };
        static Context context;
        context = {&decoder, clock.get()};
        input->setCallback(
            [](double, std::vector<unsigned char> *message, void *data) {
                auto *c = static_cast<Context *>(data);
                if (c->decoder->push(message->data(), message->size()) && c->decoder->current()) c->clock->received(*c->decoder->current());
            },
            &context);
        if (!openPort(*input, mtcIn)) {
            std::fprintf(stderr, "no MIDI input named %s\n", mtcIn.c_str());
            return 1;
        }
    }
    std::unique_ptr<tc::TimecodeRouter> router;
    if (!mtcOut.empty()) {
        router = std::make_unique<tc::TimecodeRouter>(
            tc::TimecodeRouter::AudioFactory(), 48000,
            [](const tc::MidiOutput &m, std::string *error) -> std::shared_ptr<tc::TimecodeRouter::MidiPort> {
                try {
                    auto port = std::make_shared<RtPort>();
                    if (openPort(port->out, m.port)) return port;
                    *error = "Port not found";
                } catch (const RtMidiError &e) {
                    *error = e.getMessage();
                }
                return nullptr;
            });
        tc::TimecodeRouter::Stream stream;
        stream.output = 1;
        stream.read = [clock] { return clock->sent(); };
        stream.routes = {tc::tcroute::midi(1)};
        router->configure({stream}, {tc::MidiOutput{1, "pxs-headless", mtcOut}}, {});
    }
#endif

    std::string shown;
    loop.every(10, [&] {
        server.pollSubscriptions(); // /timecode moves on its own
        const tc::Timecode t = clock->shown().timecode();
        const std::string text = t.toString().substr(0, 8); // a line a second
        if (text != shown) {
            shown = text;
            say("timecode " + t.toString());
        }
    });

    gLoop = &loop;
    std::signal(SIGINT, interrupted);
    std::signal(SIGTERM, interrupted);
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    runFor(loop, seconds);
    server.stop();
    return 0;
}

int discover(const std::vector<std::string> &args)
{
    double seconds = 3;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--seconds" && i + 1 < args.size()) seconds = std::atof(args[++i].c_str());
        else return usage();
    }
    net::Loop loop;
    net::Discovery discovery(loop);
    discovery.log = say;
    discovery.found = [](const mdns::Device &d) { say("+ " + d.name + "  " + mdns::ipv4Text(d.address) + " " + std::to_string(d.port)); };
    discovery.lost = [](const mdns::Device &d) { say("- " + d.name); };
    if (!discovery.start()) return 1;
    gLoop = &loop;
    std::signal(SIGINT, interrupted);
    runFor(loop, seconds);
    return 0;
}

std::string shownValue(const ValueList &values)
{
    std::string out;
    for (const Value &v : values) out += (out.empty() ? "" : " ") + v.text();
    return out;
}

void print(const tree::RemoteNode &n)
{
    if (n.hasValue()) say(n.path + "  " + n.type + (n.value.empty() ? "" : "  " + shownValue(n.value)));
    for (const auto &c : n.children) print(c.second);
}

// A word of the command line as the value of a type tag
Value valueFor(char tag, const std::string &word)
{
    if (tag == 's' || tag == 'S' || tag == 'c' || tag == 'b' || (tag == 'r' && !word.empty() && word[0] == '#')) return Value(word);
    if (tag == 'T' || tag == 'F') return Value(Value(word).truthy());
    return Value(parseNumber(word).value_or(0));
}

int browse(const std::vector<std::string> &args)
{
    if (args.size() < 2) return usage();
    const std::string host = args[0];
    const auto port = std::uint16_t(std::atoi(args[1].c_str()));
    std::vector<std::string> listened;
    std::vector<std::pair<std::string, std::string>> writes;
    double seconds = 0;
    for (std::size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--listen" && i + 1 < args.size()) listened.push_back(args[++i]);
        else if (args[i] == "--set" && i + 2 < args.size()) {
            writes.emplace_back(args[i + 1], args[i + 2]);
            i += 2;
        } else if (args[i] == "--seconds" && i + 1 < args.size()) seconds = std::atof(args[++i].c_str());
        else return usage();
    }
    net::Loop loop;
    net::OscQueryClient client(loop);
    int status = 0;
    client.failed = [&](const std::string &why) {
        std::fprintf(stderr, "%s\n", why.c_str());
        status = 1;
        loop.stop();
    };
    client.valueChanged = [](const std::string &path, const ValueList &v) { say(path + " = " + shownValue(v)); };
    client.ready = [&] {
        say(client.name());
        print(client.tree().root());
        for (const auto &[path, word] : writes) {
            const tree::RemoteNode *n = client.tree().find(path);
            ValueList values;
            if (n && !oscquery::isMomentaryAction(*n)) values.push_back(valueFor(n->type.empty() ? 's' : n->type[0], word));
            if (!client.write(path, values)) {
                std::fprintf(stderr, "cannot write %s\n", path.c_str());
                status = 1;
            }
        }
        for (const std::string &path : listened) client.listen(path);
        if (listened.empty()) loop.after(100, [&loop] { loop.stop(); });
    };
    client.open(host, port);
    gLoop = &loop;
    std::signal(SIGINT, interrupted);
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    runFor(loop, seconds);
    return status;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2) return usage();
    const std::string command = argv[1];
    const std::vector<std::string> args(argv + 2, argv + argc);
    if (command == "serve") return serve(args);
    if (command == "discover") return discover(args);
    if (command == "browse") return browse(args);
    return usage();
}
