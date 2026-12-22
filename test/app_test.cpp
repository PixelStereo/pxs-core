// The App: what it declares, animates, keeps and saves, and what a client does to it over the network
#include <pxs/core/app/app.h>
#include <pxs/core/frame_clock.h>
#include <pxs/core/net/client.h>

#include "check.h"

#include <cmath>
#include <filesystem>
#include <thread>
#include <vector>

using namespace pxs::core;

namespace {

app::Options local()
{
    app::Options o;
    o.localOnly = true;
    return o;
}

bool near(double a, double b, double e = 1e-6) { return std::fabs(a - b) <= e; }

void declares()
{
    app::App a("Test", local());
    auto &level = a.number("/mix/level", 0.5, 0, 1);
    auto &on = a.toggle("/mix/on", true);
    auto &name = a.text("/mix/name", "Front");
    CHECK(near(level, 0.5) && on.value() && name.value() == "Front");
    CHECK(a.tree().find("/mix/level") != nullptr);
    CHECK(a.tree().check().empty()); // what a client counts on: type, access, value, range

    std::vector<double> told;
    level.onChange([&](double v) { told.push_back(v); });
    level = 0.25;
    CHECK(near(level, 0.25) && told.size() == 1 && near(told[0], 0.25));
    level = 0.25; // the same: nobody is told
    CHECK(told.size() == 1);
    level = 7;    // held in its range
    CHECK(near(level, 1) && told.size() == 2);

    int flashed = 0;
    a.action("/mix/flash", [&] { ++flashed; });
    CHECK(a.tree().write("/mix/flash", {}) != tree::WriteResult::Rejected && flashed == 1);

    // a path with a space: OSC's rule, the container is made
    a.number("/a b/x", 0, 0, 1);
    CHECK(a.tree().find("/a_b/x") != nullptr);
}

void animates()
{
    app::App a("Test", local());
    auto &level = a.number("/level", 0.5, 0, 1);
    std::vector<double> told;
    level.onChange([&](double v) { told.push_back(v); });

    CHECK(!a.oscillate("/nothing", 4, 0, 1));
    CHECK(!a.oscillate("/level", 0, 0, 1));
    CHECK(a.oscillate("/level", 4, 0.2, 0.8));
    double lo = 1, hi = 0;
    for (int i = 0; i < 400; ++i) {
        a.step(0.01);
        lo = std::min(lo, level.value());
        hi = std::max(hi, level.value());
    }
    CHECK(!told.empty());
    CHECK(lo >= 0.2 - 1e-9 && hi <= 0.8 + 1e-9);
    CHECK(hi - lo > 0.5); // a whole turn (4 s) was played: nearly the whole span

    CHECK(a.stopAnimation("/level"));
    a.step(0.01); // takes the removal
    const double held = level.value();
    a.step(1);
    CHECK(near(level, held));

    // a ramp, once: ends where it says and stays
    CHECK(a.ramp("/level", 0, 1, 2));
    a.step(0.001);
    for (int i = 0; i < 300; ++i) a.step(0.01);
    CHECK(near(level, 1, 1e-3));
}

void keepsPresets()
{
    app::App a("Test", local());
    auto &level = a.number("/level", 0.1, 0, 1);
    auto &name = a.text("/name", "A");
    a.store("low");
    level = 0.9;
    name = "B";
    a.store("high");
    CHECK(a.presets() == (std::vector<std::string>{"low", "high"})); // in the order they were stored
    CHECK(!a.recall("nothing"));

    CHECK(a.recall("low"));
    CHECK(near(level, 0.1) && name.value() == "A");

    // over a fade: on its way, then there
    CHECK(a.recall("high", 1));
    a.step(0.5);
    CHECK(level.value() > 0.1 && level.value() < 0.9);
    a.step(0.6);
    CHECK(near(level, 0.9));
    CHECK(a.forget("low") && !a.recall("low"));
}

// Opening a project ends the fades that were running, also on what the project does not hold; a project that is refused changes nothing
void loadingAProjectEndsTheFades()
{
    app::App a("Test", local());
    auto &level = a.number("/level", 0.1, 0, 1);
    auto &other = a.number("/other", 0.2, 0, 1);
    a.store("high");
    const auto project = a.toJson();
    level = 0.9;
    other = 0.9;
    a.store("away");
    level = 0.1;
    other = 0.2;
    CHECK(a.recall("away", 1));
    a.step(0.2);
    const double moving = level.value();
    CHECK(moving > 0.1);
    CHECK(!a.load("not json")); // refused: the fade goes on
    a.step(0.2);
    CHECK(level.value() > moving);
    app::App b("Other", local());
    b.number("/level", 0.5, 0, 1);
    b.number("/other", 0.5, 0, 1);
    auto &extra = b.number("/extra", 0.5, 0, 1); // the project does not hold it
    b.store("away");
    auto *away = b.library().at(0);
    away->values.erase("/level");
    away->values.erase("/other");
    away->values["/extra"] = "[1.0]";
    CHECK(b.recall("away", 2));
    b.step(0.5);
    const double before = extra.value();
    CHECK(before > 0.5 && before < 1.0);
    CHECK(b.load(project));
    b.step(1.6);
    CHECK(near(extra, before)); // the fade is over
}

void presetsAreALibrary()
{
    app::App a("Test", local());
    auto &level = a.number("/level", 0.1, 0, 1);
    CHECK(a.store("one"));
    const auto id = a.library().presets()[0].id;
    a.library().at(0)->fade = 3;

    // storing again replaces the values and keeps what the preset is (its id, its fade)
    level = 0.8;
    CHECK(a.store("one"));
    CHECK(a.presets().size() == 1 && a.library().presets()[0].id == id && a.library().presets()[0].fade == 3);
    level = 0.2;
    CHECK(a.recall("one") && near(level, 0.8));

    // a locked preset is not replaced or forgotten, and can still be recalled
    a.library().setLocked(0, true);
    level = 0.5;
    CHECK(!a.store("one") && !a.forget("one"));
    CHECK(a.recall("one") && near(level, 0.8));

    // the library and the project: scopes and locks are kept with the presets
    a.library().setCustomScope({"/@scope/x", "X", {"/level"}});
    const auto project = a.toJson();
    app::App b("Other", local());
    auto &other = b.number("/level", 0, 0, 1);
    CHECK(b.load(project));
    CHECK(b.presets() == std::vector<std::string>{"one"});
    CHECK(b.library().isLocked(0) && b.library().presets()[0].id == id);
    CHECK(b.library().customScopes().size() == 1 && b.library().customScopes()[0].name == "X");
    CHECK(b.recall("one") && near(other, 0.8));
}

void cutAndReplace()
{
    app::App a("Fades", local());
    auto &left = a.number("/left", 0, 0, 1);
    auto &right = a.number("/right", 0, 0, 1);
    const auto empty = a.toJson();
    tree::Preset cut;
    cut.values["/left"] = "[0]";
    a.library().add(cut, "cut");
    left = 1;
    right = 1;
    CHECK(a.store("full"));
    left = 0;
    right = 0;
    CHECK(a.recall("full", 10));
    a.step(2);
    CHECK(near(left, 0.2) && near(right, 0.2));
    CHECK(a.recall("cut"));
    a.step(1);
    CHECK(near(left, 0) && near(right, 0.3));
    CHECK(!a.load("{}"));
    a.step(1);
    CHECK(near(right, 0.4));
    CHECK(a.oscillate("/left", 1, 0, 1));
    CHECK(a.load(empty));
    a.step(1);
    CHECK(near(left, 0) && near(right, 0) && !a.animations().find("/left"));

    a.library().add(cut, "cut");
    tree::Preset up;
    up.values["/left"] = "[1]";
    a.library().add(up, "up");
    left.onChange([&](double v) { if (v > 0) CHECK(a.recall("cut")); });
    CHECK(a.recall("up", 1));
    a.step(0.5);
    CHECK(near(left, 0));
    a.step(0.5);
    CHECK(near(left, 0));
}

void savesTheProject()
{
    std::string project;
    double saved = 0;
    {
        app::App a("Test", local());
        auto &level = a.number("/level", 0.1, 0, 1);
        a.text("/name", "Front");
        a.store("start");
        level = 0.7;
        CHECK(a.oscillate("/level", 4, 0.2, 0.8));
        a.step(0.01);
        saved = level.value(); // the oscillator took it from 0.7 to where it is
        project = a.toJson();
    }
    app::App b("Other", local());
    auto &level = b.number("/level", 0, 0, 1);
    auto &name = b.text("/name", "");
    CHECK(b.load(project));
    CHECK(near(level, saved) && name.value() == "Front");
    CHECK(b.presets() == std::vector<std::string>{"start"});
    CHECK(b.animations().find("/level") != nullptr);
    CHECK(b.recall("start") && b.animations().find("/level") != nullptr);

    // all or nothing: a text that is not a project changes nothing
    const double before = level.value();
    CHECK(!b.load("not json") && !b.load("{}") && !b.load(R"({"version":99,"state":{}})"));
    CHECK(near(level, before));

    const std::string file = "app_test_project.json";
    CHECK(b.save(file));
    auto standalone = app::App::fromProject(file, "Standalone", local());
    CHECK(standalone && standalone->tree().find("/level") && standalone->tree().find("/name"));
    CHECK(standalone && standalone->presets() == b.presets());
    CHECK(standalone && standalone->toJson() == b.toJson());
    app::App c("Third", local());
    auto &third = c.number("/level", 0, 0, 1);
    c.text("/name", "");
    CHECK(c.open(file) && near(third, before)); // what b held when it saved
    CHECK(!c.open("a file that is not there"));
    CHECK(c.save(file) && !std::filesystem::exists(file + ".part")); // over the one there
    CHECK(!c.save("a directory that is not there/project.json"));
#ifdef __linux__
    CHECK(!c.save("/dev/full")); // a disk with no room left
#endif
    std::remove(file.c_str());
}

void isOnTheNetwork()
{
    app::App a("Test", local());
    auto &level = a.number("/mix/level", 0.5, 0, 1);
    int goes = 0;
    a.action("/mix/go", [&] { ++goes; });
    net::ServiceOptions options;
    options.localOnly = true;
    CHECK(a.service().start(options));

    net::OscQueryClient client(a.loop());
    bool ready = false;
    std::vector<ValueList> heard;
    client.ready = [&] { ready = true; };
    client.valueChanged = [&](const std::string &path, const ValueList &v) {
        if (path == "/mix/level") heard.push_back(v);
    };
    client.open("localhost", a.httpPort());
    CHECK(a.loop().runUntil([&] { return ready; }, 5000));
    CHECK(client.tree().find("/mix/level") != nullptr && client.tree().find("/mix/go") != nullptr);
    client.listen("/mix/level");
    CHECK(a.loop().runUntil([&] { return !heard.empty(); }, 5000));

    // the client writes, over OSC: the handle has it
    CHECK(client.write("/mix/level", {Value(0.25)}));
    CHECK(client.write("/mix/go", {}));
    CHECK(a.loop().runUntil([&] { return near(level, 0.25) && goes == 1; }, 3000));

    // the code writes: the listener is told
    heard.clear();
    level = 0.75;
    CHECK(a.loop().runUntil([&] { return !heard.empty() && heard.back() == ValueList{Value(0.75)}; }, 3000));

    // another thread asks, and it is done on the App's
    bool onOwner = false;
    std::thread([&] { a.post([&] { level = 0.5; onOwner = true; }); }).join();
    CHECK(a.loop().runUntil([&] { return onOwner; }, 3000));
    CHECK(near(level, 0.5));
}

void runsAndStops()
{
    app::App a("Test", local());
    a.number("/level", 0.5, 0, 1);
    std::thread([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        a.stop();
    }).detach();
    CHECK_EQ(a.run(), 0); // until it is stopped
}

void isPumpedByAnotherLoop()
{
    app::App a("Test", local());
    auto &level = a.number("/level", 0, 0, 1);
    int changes = 0;
    a.onChange([&] { ++changes; });
    CHECK(a.start());
    CHECK(changes > 0); // the sockets of the service
    const auto sockets = a.waitingOn();
    CHECK(sockets.size() >= 3); // the wake-up, OSC, HTTP
    const int rest = a.nextDueMs(); // nothing moves: no frame is due (the service has timers of its own, none this short)
    CHECK(rest < 0 || rest > 1000 / 60 + 1);
    a.ramp("/level", 0, 1, 0.1);
    const int due = a.nextDueMs(); // the frame
    CHECK(due >= 0 && due <= 1000 / 60 + 1);
    // What a toolkit does: sleeps until a socket or the clock, then pumps without waiting
    for (int i = 0; i < 200 && level.value() < 1; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(std::max(0, a.nextDueMs())));
        a.pump(0);
    }
    CHECK(near(level.value(), 1));
    for (int i = 0; i < 5; ++i) a.pump(0); // the ramp is over: the frames stop, and an application at rest sleeps again
    const int after = a.nextDueMs();
    CHECK(after < 0 || after > 1000 / 60 + 1);
    a.recall("nothing"); // no such preset: nothing starts
    a.store("one");
    level = 0;
    CHECK(a.recall("one", 0.1));
    const int fading = a.nextDueMs(); // a fade moves on the frames
    CHECK(fading >= 0 && fading <= 1000 / 60 + 1);
    a.shutdown();
    CHECK(a.waitingOn().size() == 1); // only the wake-up is left
}

} // namespace

int main()
{
    declares();
    animates();
    keepsPresets();
    loadingAProjectEndsTheFades();
    presetsAreALibrary();
    for (const double hz : {24.0, 25.0, 30.0, 60.0, 120.0, 24000.0 / 1001.0, 60000.0 / 1001.0, 1000.0}) {
        const FrameSchedule schedule(hz);
        std::int64_t deadline = 0;
        for (int i = 1; i <= 100000; ++i) {
            deadline = schedule.nextMs(deadline);
            const bool onGrid = std::abs(double(deadline) - double(i) * 1000.0 / hz) <= 0.500001;
            CHECK(onGrid);
            if (!onGrid) break;
        }
    }
    CHECK(FrameSchedule(80).nextMs(12) == 13);
    CHECK(FrameSchedule(60).nextMs(1001) == 1017);
    CHECK(FrameSchedule(60).nextMs(1018) == 1033);
    FrameClock clock;
    auto now = FrameClock::Clock::time_point{};
    clock.start(now);
    double total = 0;
    for (int i = 0; i < 625; ++i) {
        now += std::chrono::microseconds(16400);
        total += clock.tick(now);
    }
    CHECK(std::abs(total - 10.25) < 1e-9);
    cutAndReplace();
    savesTheProject();
    isOnTheNetwork();
    runsAndStops();
    isPumpedByAnotherLoop();
    return pxs_test::finish("app");
}
