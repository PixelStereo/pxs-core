// The cue player on the command line (cue_player.h says what it publishes). A project is read if it is there, and written at the end.
#include "common/command_line.h"
#include "cue_player/cue_player.h"

#include <pxs/core/midi/ports.h>

#include <filesystem>
#include <fstream>
#include <iterator>

using namespace pxs;

namespace {

int usage()
{
    std::fprintf(stderr, "usage: pxs-cue-player [--name N] [--osc PORT] [--http PORT] [--local] [--no-announce] [--seconds S]\n"
                         "    [--channels N] [--project FILE] [--rate 24|25|29.97|30] [--run] [--mtc-in PORT]\n");
    return 2;
}

} // namespace

int main(int argc, char **argv)
{
    core::app::Options options;
    apps::Timecode::Settings timecode;
    std::string name = "Cue Player", project, word;
    int channels = 12;
    double seconds = 0;
    apps::Words words(argc, argv);
    while (words.next(word)) {
        if (words.network(word, options)) continue;
        if (word == "--name") name = words.text();
        else if (word == "--seconds") seconds = words.seconds();
        else if (word == "--channels") channels = words.number();
        else if (word == "--project") project = words.text();
        else if (word == "--run") timecode.run = true;
        else if (word == "--mtc-in" && core::midi::available()) timecode.mtcIn = words.text();
        else if (word != "--rate" || !apps::Timecode::rateFrom(words.text(), &timecode.rate)) words.wrong();
    }
    if (!words.ok() || channels < 1 || channels > 4096) return usage();

    apps::CuePlayer player(name, options, channels, timecode);
    if (!project.empty() && std::filesystem::exists(project)) {
        std::ifstream in(project, std::ios::binary);
        if (!player.load(std::string{std::istreambuf_iterator<char>(in), {}})) { // left as it is: not written over at the end
            std::fprintf(stderr, "%s is not a cue player's project\n", project.c_str());
            return 1;
        }
    }
    std::string error;
    if (!player.timecode().openPorts(&error)) {
        std::fprintf(stderr, "MIDI input %s: %s\n", timecode.mtcIn.c_str(), error.c_str());
        return 1;
    }
    const int status = apps::runUntilInterrupted(player.app(), seconds);
    if (project.empty()) return status;
    std::ofstream out(project, std::ios::binary);
    out << player.toJson();
    out.close();
    if (!out) std::fprintf(stderr, "cannot write %s\n", project.c_str());
    return out ? status : 1;
}
