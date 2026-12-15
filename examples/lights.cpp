// A complete pxs-core application: two parameters on the network, an animation, a preset, a project file. It answers OSC on UDP and
// OSCQuery on HTTP and WebSocket, and says so on the network, until it is stopped (Ctrl-C).
#include <pxs/core/app/app.h>

#include <csignal>
#include <cstdio>

int main(int argc, char **argv)
{
    using namespace pxs::core;
    app::App app("Lights");

    auto &level = app.number("/mix/level", 0.5, 0, 1);
    app.toggle("/mix/on", true);
    app.action("/mix/flash", [&] { level = 1; });

    level.onChange([](double v) { std::printf("level %.2f\n", v); });
    app.oscillate("/mix/level", 4, 0.2, 0.8);
    app.store("dim");
    if (argc > 2 || (argc == 2 && !app.open(argv[1]))) {
        std::fprintf(stderr, "Expected an optional Lights project file\n");
        return 1;
    }

    static app::App *running = &app;
    std::signal(SIGINT, [](int) { running->stop(); });
    return app.run();
}
