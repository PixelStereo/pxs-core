// The console on the command line: a patch, a few mappings, or a project file (dmx_console.h says what it publishes).
//
//   pxs-dmx-console --artnet 192.168.1.20 --fixture front 1 1 dimmer,red,green,blue --cc 7 /front/dimmer --smooth 0.2 --save show.json
//   pxs-dmx-console --project show.json
#include "common/command_line.h"
#include "dmx_console/dmx_console.h"

#include <sstream>

using namespace pxs;
using namespace pxs::core;

namespace {

int usage()
{
    std::fprintf(stderr, "usage: pxs-dmx-console [--name N] [--osc PORT] [--http PORT] [--local] [--no-announce] [--seconds S]\n"
                         "    [--project FILE]                                    or a patch:\n"
                         "    [--artnet IPV4|broadcast] [--sacn IPV4|multicast]   an output; the fixtures after it are on it\n"
                         "    [--fixture NAME UNIVERSE CHANNEL dimmer,red,pan:16] a fixture (\":16\": two channels)\n"
                         "    [--cc CONTROLLER PATH] [--map OSC_ADDRESS PATH]     a mapping\n"
                         "    [--smooth SECONDS]                                  a filter on the mapping before it\n"
                         "    [--save FILE]                                       keeps all of it as a project, now and at the end\n");
    return 2;
}

dmx::Output outputTo(dmx::Protocol protocol, const std::string &where)
{
    dmx::Output output;
    output.protocol = protocol;
    output.name = output.sacn() ? "sACN" : "Art-Net";
    if (where == (output.sacn() ? "multicast" : "broadcast")) return output;
    output.delivery = dmx::Delivery::Unicast;
    output.destinations = {where};
    return output;
}

std::vector<std::string> split(const std::string &list)
{
    std::vector<std::string> out;
    std::istringstream in(list);
    for (std::string one; std::getline(in, one, ',');)
        if (!one.empty()) out.push_back(one);
    return out;
}

} // namespace

int main(int argc, char **argv)
{
    app::Options options;
    apps::DmxConsole::Patch patch;
    std::vector<std::pair<interaction::Interaction, std::string>> maps;
    std::string name = "DMX Console", project, save, word;
    std::uint64_t output = 0;
    double seconds = 0;
    apps::Words words(argc, argv);
    while (words.next(word)) {
        if (words.network(word, options)) continue;
        if (word == "--name") name = words.text();
        else if (word == "--seconds") seconds = words.seconds();
        else if (word == "--project") project = words.text();
        else if (word == "--save") save = words.text();
        else if (word == "--artnet" || word == "--sacn") {
            const auto made = outputTo(word == "--sacn" ? dmx::Protocol::Sacn : dmx::Protocol::ArtNet, words.text());
            if (const auto why = made.validate(); words.ok() && !why.empty()) {
                std::fprintf(stderr, "%s\n", why.c_str());
                return 2;
            }
            output = patch.addOutput(made);
        } else if (word == "--fixture") {
            const std::string fixture = words.text();
            const int universe = words.number(), channel = words.number();
            const auto id = patch.addFixture(fixture, output, universe, channel, split(words.text()));
            const auto &made = *patch.registry.findDevice(id);
            const std::string why = output ? patch.problem(made) : "name its output first (--artnet, --sacn)";
            if (words.ok() && !why.empty()) {
                std::fprintf(stderr, "%s: %s\n", fixture.c_str(), why.c_str());
                return 2;
            }
        } else if (word == "--cc") {
            const int controller = words.number();
            if (controller < 0 || controller > 127) words.wrong();
            maps.emplace_back(interaction::fromController(controller), words.text());
        } else if (word == "--map") {
            const std::string address = words.text();
            maps.emplace_back(interaction::fromOsc(address), words.text());
        } else if (word == "--smooth" && !maps.empty()) {
            auto stage = interaction::Stage::made(filter::Kind::Average);
            stage.a = words.seconds();
            maps.back().first.filters.push_back(stage);
        } else words.wrong();
    }
    if (!words.ok() || (project.empty() == patch.outputs.empty())) return usage();

    std::unique_ptr<apps::DmxConsole> console;
    if (project.empty()) console = std::make_unique<apps::DmxConsole>(name, options, std::move(patch));
    else {
        const auto text = app::readFile(project);
        std::string error = "cannot be read";
        if (text) console = apps::DmxConsole::fromJson(*text, name, options, &error);
        if (!console) {
            std::fprintf(stderr, "%s: %s\n", project.c_str(), error.c_str());
            return 1;
        }
    }
    for (const auto &[source, path] : maps)
        if (!console->app().map(source, path)) {
            std::fprintf(stderr, "nothing at %s\n", path.c_str());
            return 2;
        }
    for (const auto &problem : console->problems()) std::fprintf(stderr, "%s\n", problem.c_str());
    console->sendingFailed = [](const std::string &output, const std::string &error) {
        std::fprintf(stderr, "%s: %s\n", output.c_str(), error.c_str());
    };
    const auto &registry = console->patch().registry;
    for (const auto &both : registry.dmxOverlaps()) // allowed, but the last one patched has the channel
        std::fprintf(stderr, "%s and %s are both on channel %d of universe %d\n", registry.findDevice(both.first)->name.c_str(),
                     registry.findDevice(both.second)->name.c_str(), both.channel, both.universe);
    // Now, so that what cannot be written is known before the show; and at the end, with the levels and the presets made meanwhile
    if (!save.empty() && !apps::keep(save, console->toJson())) return 1;
    if (midi::available()) console->listenToMidi();
    const int status = apps::runUntilInterrupted(console->app(), seconds);
    return save.empty() || apps::keep(save, console->toJson()) ? status : 1;
}
