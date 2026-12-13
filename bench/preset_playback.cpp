// Single-threaded microbenchmark. Counts ordinary C++ heap allocations during a fade, excluding preparation.
#include <pxs/core/tree/preset.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <new>

static std::size_t allocations;
void *operator new(std::size_t n)
{
    ++allocations;
    if (void *p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

int main()
{
    using namespace pxs::core;
    tree::Tree tree;
    tree::Preset preset;
    preset.fade = 10;
    double sum = 0;
    for (int i = 0; i < 100; ++i) {
        const auto path = "/xy" + std::to_string(i);
        auto &node = tree.add(path);
        node.type = "ff";
        node.access = 3;
        node.get = [] { return ValueList{0.f, 0.f}; };
        node.set = [&](const ValueList &v) {
            sum += v.front().number().value();
            return true;
        };
        preset.values[path] = "[1920,1080]";
    }
    tree::PresetPlayback playback;
    playback.start(tree, preset);
    allocations = 0;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 300; ++i) playback.advance(tree, 1.0 / 60);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    std::printf("ms=%.2f allocations=%zu sum=%.2f\n",
                std::chrono::duration<double, std::milli>(elapsed).count(), allocations, sum);
    return sum > 0 ? 0 : 1;
}
