// The same application as lights.cpp, on the pieces of pxs-core without app::App: what each part does, and what App takes off your hands.
#include <pxs/core/animation/registry.h>
#include <pxs/core/net/loop.h>
#include <pxs/core/net/server.h>
#include <pxs/core/tree/model.h>
#include <pxs/core/tree/parameter.h>
#include <pxs/core/tree/preset.h>

#include <csignal>
#include <cstdio>

using namespace pxs::core;

namespace {
net::Loop *running = nullptr;
}

int main()
{
    net::Loop loop;
    tree::Tree tree;
    double level = 0.5;
    bool on = true;

    auto param = std::make_unique<tree::Parameter>("level", "level", tree::Parameter::Type::Float);
    param->range(0, 1).byDefault(Value(level)).animatable().bind([&] { return Value(level); }, [&](const Value &v) {
        const double now = v.number().value_or(level);
        if (now == level) return;
        level = now;
        std::printf("level %.2f\n", level);
    });
    tree.add("/mix/level", std::move(param));
    auto toggle = std::make_unique<tree::Parameter>("on", "on", tree::Parameter::Type::Bool);
    toggle->byDefault(Value(on)).bind([&] { return Value(on); }, [&](const Value &v) { on = v.truthy(); });
    tree.add("/mix/on", std::move(toggle));
    tree.addAction("/mix/flash", "N", [&](const ValueList &) {
        tree.write("/mix/level", {Value(1.0)});
        return true;
    });

    tree::PresetPlayback playback;
    animation::TreeSink sink(tree, &playback);
    animation::Registry animations;
    animation::Animation wave;
    wave.duration = 4;
    wave.state = timeline::State::Playing;
    animation::Track track;
    track.oscillating = true;
    track.oscillator = {timeline::Wave::Sine, 4, 0.5, 0.3, 0, 1};
    wave.tracks.push_back(track);
    animations.set("/mix/level", wave);
    tree::Preset dim = tree::capture(tree, {}, {}, &animations);

    auto last = net::Loop::nowMs();
    loop.every(16, [&] {
        const auto now = net::Loop::nowMs();
        const double dt = double(now - last) / 1000.0;
        last = now;
        playback.advance(tree, dt);
        animations.step(dt, sink);
    });

    net::OscService service(loop, tree, "Lights");
    if (!service.start()) return 1;

    running = &loop;
    std::signal(SIGINT, [](int) { running->stop(); });
    loop.run();
    service.stop();
    return 0;
}
