// An application without a user interface, on pxs-core alone: serves a tree with a timecode over OSCQuery, and consumes the
// trees of others.
//
//   pxs-headless serve [--name N] [--osc PORT] [--http PORT] [--local] [--no-announce]
//                      [--rate 24|25|29.97|30] [--start HH:MM:SS:FF] [--run] [--seconds S]
//                      [--mtc-out PORT] [--mtc-in PORT]            (with PXS_CORE_BUILD_RTMIDI)
//                      (the timecode server of apps/timecode_server)
//   pxs-headless discover [--seconds S] [--json]
//   pxs-headless browse HOST PORT [--listen PATH]... [--set PATH VALUE]... [--seconds S] [--json]
//   pxs-headless get HOST PORT PATH [--json]
//   pxs-headless set HOST PORT PATH VALUE
//   pxs-headless link HOST PORT HOST PORT FROM TO [FROM TO]... [--seconds S]
//                      (what the first application has at FROM drives the second one's TO)
#include <pxs/core/app/app.h>
#include <pxs/core/net/client.h>
#include <pxs/core/net/discovery.h>
#include <pxs/core/net/server.h>
#include <pxs/core/tree/model.h>

#include "common/command_line.h"
#include "timecode_server/timecode_server.h"

#include <csignal>
#include <cstdio>
#include <charconv>
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

using namespace pxs::core;
using pxs::apps::say;

namespace {

int usage()
{
    std::fprintf(stderr,
                 "usage: pxs-headless serve %s"
                 "       pxs-headless project FILE [--name N] [--local] [--osc PORT] [--http PORT] [--seconds S]\n"
                 "       pxs-headless discover [--seconds S] [--json]\n"
                 "       pxs-headless browse HOST PORT [--listen PATH]... [--set PATH VALUE]... [--seconds S] [--json]\n"
                 "       pxs-headless get HOST PORT PATH [--json]\n"
                 "       pxs-headless set HOST PORT PATH VALUE\n"
                 "       pxs-headless link HOST PORT HOST PORT FROM TO [FROM TO]... [--seconds S]\n",
                 pxs::apps::kTimecodeServerUsage);
    return 2;
}

void runFor(net::Loop &loop, double seconds)
{
    static net::Loop *running = nullptr;
    running = &loop;
    pxs::apps::onInterrupt([](int) { running->stop(); }); // Loop::stop may be called from a signal handler
    if (seconds > 0) loop.after(int(std::ceil(seconds * 1000)), [&loop] { loop.stop(); });
    loop.run();
    pxs::apps::onInterrupt(SIG_DFL);
}

bool readPort(const std::string &word, std::uint16_t &port)
{
    const auto end = word.data() + word.size();
    const auto result = std::from_chars(word.data(), end, port);
    return result.ec == std::errc{} && result.ptr == end;
}

bool readDuration(const std::string &word, double &seconds)
{
    const auto n = parseNumber(word);
    if (!n || !std::isfinite(*n) || *n < 0 || *n * 1000 > std::numeric_limits<int>::max()) return false;
    seconds = *n;
    return true;
}

using Json = nlohmann::json;
void emitJson(const Json &value)
{
    say(value.dump(-1, ' ', false, Json::error_handler_t::replace));
}

int discover(const std::vector<std::string> &args)
{
    bool json = false;
    double seconds = 3;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--json") json = true;
        else if (args[i] == "--seconds" && i + 1 < args.size()) { if (!readDuration(args[++i], seconds)) return usage(); }
        else return usage();
    }
    net::Loop loop;
    net::Discovery discovery(loop);
    if (!json) discovery.log = say;
    discovery.found = [json](const mdns::Device &d) {
        if (json) return emitJson({{"event", "found"}, {"name", d.name}, {"host", mdns::ipv4Text(d.address)}, {"port", d.port}});
        say("+ " + d.name + "  " + mdns::ipv4Text(d.address) + " " + std::to_string(d.port)); };
    discovery.lost = [json](const mdns::Device &d) {
        if (json) return emitJson({{"event", "lost"}, {"name", d.name}});
        say("- " + d.name); };
    if (!discovery.start()) return 1;
    runFor(loop, seconds);
    return 0;
}

std::string shownValue(const ValueList &values)
{
    std::string out;
    for (const Value &v : values) out += (out.empty() ? "" : " ") + v.text();
    return out;
}

void print(const oscquery::RemoteNode &n)
{
    if (n.hasValue()) say(n.path + "  " + n.type + (n.value.empty() ? "" : "  " + shownValue(n.value)));
    for (const auto &c : n.children) print(c.second);
}

// A word of the command line as the value of a type tag
std::optional<Value> valueFor(char tag, const std::string &word)
{
    if (tag == 's' || tag == 'S' || tag == 'c' || tag == 'b' || (tag == 'r' && !word.empty() && word[0] == '#')) return Value(word);
    if (tag == 'T' || tag == 'F') {
        if (word == "true" || word == "1") return Value(true);
        if (word == "false" || word == "0") return Value(false);
        return {};
    }
    const auto number = parseNumber(word);
    if (!number || !std::isfinite(*number)) return {};
    if (tag == 'f' && std::abs(*number) > std::numeric_limits<float>::max()) return {};
    if (tag == 'i' && (*number < INT32_MIN || *number > INT32_MAX || std::trunc(*number) != *number)) return {};
    return Value(*number);
}

int browse(const std::string &command, const std::vector<std::string> &args)
{
    if (args.size() < 2) return usage();
    const std::string host = args[0];
    std::uint16_t port = 0;
    if (host.empty() || !readPort(args[1], port) || port == 0) return usage();
    bool json = false;
    std::vector<std::string> listened;
    std::vector<std::pair<std::string, std::string>> writes;
    double seconds = 0;
    if (command == "get") {
        if (args.size() == 4 && args[3] == "--json") json = true;
        else if (args.size() != 3) return usage();
    } else if (command == "set") {
        if (args.size() != 4) return usage();
        writes.emplace_back(args[2], args[3]);
    } else {
        for (std::size_t i = 2; i < args.size(); ++i) {
            if (args[i] == "--json") json = true;
            else if (args[i] == "--listen" && i + 1 < args.size()) listened.push_back(args[++i]);
            else if (args[i] == "--set" && i + 2 < args.size()) {
                writes.emplace_back(args[i + 1], args[i + 2]);
                i += 2;
            } else if (args[i] == "--seconds" && i + 1 < args.size()) { if (!readDuration(args[++i], seconds)) return usage(); }
            else return usage();
        }
    }
    net::Loop loop;
    net::OscQueryClient client(loop);
    int status = 1; // timeout before discovery is a failure
    client.failed = [&](const std::string &why) {
        std::fprintf(stderr, "%s\n", why.c_str());
        status = 1;
        loop.stop();
    };
    client.valueChanged = [&](const std::string &path, const ValueList &v) {
        if (json) say(oscquery::remoteNodeJson(client.tree(), path));
        else say(path + " = " + shownValue(v));
    };
    client.ready = [&] {
        status = 0;
        if (command == "get") {
            const auto *node = client.tree().find(args[2]);
            if (!node || node->value.empty()) {
                std::fprintf(stderr, "no value at %s\n", args[2].c_str());
                status = 1;
            } else say(json ? oscquery::remoteNodeJson(client.tree(), args[2]) : shownValue(node->value));
        } else if (command == "browse") {
            if (json) {
                for (const auto &path : client.tree().leaves()) say(oscquery::remoteNodeJson(client.tree(), path));
            } else {
                say(client.name());
                print(client.tree().root());
            }
        }
        for (const auto &[path, word] : writes) {
            const oscquery::RemoteNode *n = client.tree().find(path);
            ValueList values;
            if (n && !oscquery::isMomentaryAction(*n)) {
                const auto value = n->type.size() == 1 ? valueFor(n->type.front(), word) : std::nullopt;
                if (!value) {
                    std::fprintf(stderr, "invalid value for %s\n", path.c_str());
                    status = 1;
                    continue;
                }
                values.push_back(*value);
            }
            if (!client.write(path, values)) {
                std::fprintf(stderr, "cannot write %s\n", path.c_str());
                status = 1;
            }
        }
        for (const std::string &path : listened) client.listen(path);
        if (listened.empty()) loop.after(100, [&loop] { loop.stop(); });
    };
    client.open(host, port);
    runFor(loop, seconds);
    return status;
}

// Two applications, one driving the other: the values of the first are written to the second, now and at each change
int link(std::vector<std::string> args)
{
    double seconds = 0;
    if (args.size() > 2 && args[args.size() - 2] == "--seconds") {
        if (!readDuration(args.back(), seconds)) return usage();
        args.resize(args.size() - 2);
    }
    std::uint16_t fromPort = 0, toPort = 0;
    if (args.size() < 6 || args.size() % 2 || !readPort(args[1], fromPort) || !readPort(args[3], toPort) || !fromPort || !toPort)
        return usage();
    std::vector<std::pair<std::string, std::string>> links;
    for (std::size_t i = 4; i < args.size(); i += 2) links.emplace_back(args[i], args[i + 1]);

    net::Loop loop;
    net::OscQueryClient from(loop), to(loop);
    int status = 1; // until both are there
    const auto fail = [&](const std::string &why) {
        std::fprintf(stderr, "%s\n", why.c_str());
        status = 1;
        loop.stop();
    };
    const auto drive = [&](const std::string &path, const ValueList &values) {
        for (const auto &[source, target] : links)
            if (source == path && !values.empty() && !to.write(target, values)) return fail("cannot write " + target);
    };
    int ready = 0;
    const auto linked = [&] {
        if (++ready != 2) return;
        for (const auto &[source, target] : links) {
            const auto *node = from.tree().find(source);
            if (!node || !node->hasValue()) return fail("no value at " + source);
            if (!to.tree().find(target)) return fail("nothing at " + target);
        }
        status = 0;
        from.valueChanged = drive;
        for (const auto &[source, target] : links) {
            drive(source, from.tree().find(source)->value);
            from.listen(source);
        }
        if (status == 0) say("linked " + from.name() + " to " + to.name());
    };
    from.ready = to.ready = linked;
    from.failed = to.failed = fail;
    from.open(args[0], fromPort);
    to.open(args[2], toPort);
    runFor(loop, seconds);
    return status;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2) return usage();
    const std::string command = argv[1];
    const std::vector<std::string> args(argv + 2, argv + argc);
    if (command == "project") {
        if (args.empty()) return usage();
        app::Options options;
        std::string name = "Project";
        double seconds = 0;
        for (std::size_t i = 1; i < args.size(); ++i) {
            const auto &a = args[i];
            if (a == "--local") options.localOnly = true;
            else if (i + 1 == args.size()) return usage();
            else if (a == "--name") name = args[++i];
            else if (a == "--osc") { if (!readPort(args[++i], options.oscPort)) return usage(); }
            else if (a == "--http") { if (!readPort(args[++i], options.httpPort)) return usage(); }
            else if (a == "--seconds") { if (!readDuration(args[++i], seconds)) return usage(); }
            else return usage();
        }
        auto project = app::App::fromProject(args.front(), name, options);
        if (!project) {
            std::fprintf(stderr, "Cannot open scalar App project: %s\n", args.front().c_str());
            return 1;
        }
        if (!project->start()) return 1;
        emitJson(Json{{"http", project->httpPort()}, {"osc", project->oscPort()}});
        runFor(project->loop(), seconds);
        project->shutdown();
        return 0;
    }
    if (command == "serve") {
        const int status = pxs::apps::timecodeServer(args);
        return status == 2 ? usage() : status;
    }
    if (command == "link") return link(args);
    if (command == "discover") return discover(args);
    if (command == "browse" || command == "get" || command == "set") return browse(command, args);
    return usage();
}
