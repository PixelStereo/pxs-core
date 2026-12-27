// The cue player (apps/cue_player): looks recorded over the network, played by GO and by a timecode
#include "cue_player/cue_player.h"

#include "apps.h"

using namespace pxs::core;
using namespace pxs_test;
using pxs::apps::CuePlayer;
using pxs::apps::Timecode;

namespace {

void look(CuePlayer &player, double one, double two)
{
    player.channel(1) = one;
    player.channel(2) = two;
}

void isRecordedAndPlayedOverTheNetwork()
{
    CuePlayer player("Cues", local(), 2);
    CHECK(player.app().tree().check().empty());
    CHECK(player.app().start());
    Client client(player.app());
    client.listen("/cue/current");
    client.write("/cue/fade", {Value(0.0)});
    client.write("/channel/1", {Value(1.0)});
    client.write("/cue/record", {Value("warm")});
    client.write("/channel/1", {Value(0.25)});
    client.write("/cue/record", {Value("cold")});
    CHECK(client.until([&] { return player.next() == "warm" && near(player.channel(1), 0.25); }));
    client.write("/cue/go");
    CHECK(client.until([&] { return client.value("/cue/current") == Value("warm") && near(player.channel(1), 1); }));
    client.write("/cue/goto", {Value("cold")});
    CHECK(client.until([&] { return client.value("/cue/current") == Value("cold") && near(player.channel(1), 0.25); }));
    CHECK(player.next().empty() && !player.go()); // the end of the list
}

// Waits, fades and follows on the show's time, given by hand
void playsItsTiming()
{
    CuePlayer player("Cues", local(), 2);
    const auto pass = [&](double seconds) {
        player.advance(seconds);
        player.app().step(seconds);
    };
    look(player, 1, 0);
    CHECK(player.record({.name = "one", .fade = 2, .wait = 1, .follow = true}));
    CHECK(!player.record({.name = "one"}) && !player.record({}));
    look(player, 0, 1);
    CHECK(player.record({.name = "two", .fade = 1}));
    look(player, 0, 0);

    CHECK(player.go());
    pass(0.5);
    CHECK(near(player.channel(1), 0)); // its wait
    pass(0.5);
    pass(0.5);
    CHECK(player.channel(1) > 0 && player.channel(1) < 1); // its fade
    CHECK_EQ(player.current(), "one");
    pass(1);
    pass(0.5);
    CHECK_EQ(player.current(), "two"); // it followed
    pass(2);
    CHECK(near(player.channel(1), 0) && near(player.channel(2), 1));

    // A project: the same list, the same looks
    CuePlayer again("Again", local(), 2);
    CHECK(again.load(player.toJson()));
    CHECK(again.toJson() == player.toJson());
    CHECK(again.goTo("two") && !again.goTo("three"));
    CHECK(!again.load("{}") && !again.load(R"({"version":1,"app":{},"cues":{}})"));
    CHECK_EQ(again.current(), "two");
}

// The timecode plays the cues it crosses; a jump plays the one that should be there
void chasesATimecode()
{
    auto time = std::make_shared<std::int64_t>(0);
    Timecode::Settings settings;
    settings.now = [time] { return *time; };
    settings.run = true;
    CuePlayer player("Cues", local(), 2, settings);
    const auto at = [&](double seconds) {
        *time = std::llround(seconds * 1e9);
        player.timecode().publish();
        player.app().step(0.001);
    };
    look(player, 0.1, 0);
    player.record({.name = "a", .at = 10});
    look(player, 0.2, 0);
    player.record({.name = "b", .at = 20});
    look(player, 0.3, 0);
    player.record({.name = "c", .at = 30});
    at(5);
    CHECK_EQ(player.current(), "");
    at(9.9);
    at(10.1);
    CHECK_EQ(player.current(), "a");
    CHECK(near(player.channel(1), 0.1));
    at(35); // a jump over "b": not played, "c" is where the show is
    CHECK_EQ(player.current(), "c");
    CHECK(near(player.channel(1), 0.3));
    player.app().tree().write("/timecode/run", {Value(false)});
    player.app().tree().write("/timecode/locate", {});
    at(36); // held: a master that stops does not play cues
    CHECK_EQ(player.current(), "c");
}

void refusesWhatIsTooDeep()
{
    CuePlayer player("Cues", local(), 2, {});
    const std::string deep = std::string(200000, '[') + std::string(200000, ']');
    CHECK(!player.load(R"({"version":1,"app":{},"cues":)" + deep + "}"));
}

} // namespace

int main()
{
    isRecordedAndPlayedOverTheNetwork();
    playsItsTiming();
    chasesATimecode();
    refusesWhatIsTooDeep();
    return finish("cue_player");
}
