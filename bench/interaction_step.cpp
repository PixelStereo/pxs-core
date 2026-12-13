// Single-threaded microbenchmark of Runner::step: the time of a frame and the ordinary C++ heap allocations it makes, for scalar targets,
// XY points and whole colours, with the sources moving every frame ("moving") or not at all ("still").
#include <pxs/core/interaction/runner.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

static std::size_t allocations;
void *operator new(std::size_t n)
{
    ++allocations;
    if (void *p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

using namespace pxs::core;
using namespace pxs::core::interaction;

namespace {

// A host that allocates nothing itself: what is counted is the runner's
class Flat final : public Host
{
public:
    struct Slot {
        Info info;
        double value = 0;
    };
    std::unordered_map<std::string, Slot> slots;
    Slot &add(const std::string &path, int point = -1)
    {
        Slot &s = slots[path];
        s.info.max = 100;
        s.info.pointComponent = point;
        return s;
    }
    bool info(std::uint64_t, const std::string &path, Info *out) const override
    {
        const auto s = slots.find(path);
        if (s == slots.end()) return false;
        *out = s->second.info;
        return true;
    }
    bool read(std::uint64_t, const std::string &path, double *value) const override
    {
        const auto s = slots.find(path);
        if (s == slots.end()) return false;
        *value = s->second.value;
        return true;
    }
    bool write(std::uint64_t, const std::string &path, const Value &value) override
    {
        const auto s = slots.find(path);
        if (s == slots.end()) return false;
        s->second.value = value.number().value_or(0);
        return true;
    }
};

Interaction internal(const std::string &source, std::uint64_t holder, const std::string &target)
{
    Interaction it = Interaction::made(Source::Internal);
    it.sourcePath = source;
    it.holder = holder;
    it.path = target;
    return it;
}

} // namespace

int main()
{
    constexpr int n = 100; // of each kind
    constexpr int frames = 2000;
    Flat host;
    Runner runner(host);
    for (int i = 0; i < n; ++i) {
        const std::string k = "/composition/layers/layer-" + std::to_string(i) + "/"; // addresses are long: no small-string luck
        host.add(k + "s");
        host.add(k + "t");
        runner.addInteraction(internal(k + "s", 1, k + "t"));
        host.add(k + "px", 0);
        host.add(k + "py", 1);
        host.add(k + "pt/x", 0);
        host.add(k + "pt/y", 1);
        Interaction point = internal(k + "px", 1, k + "pt");
        Interaction y = internal(k + "py", 0, "");
        point.xyInputs = {y};
        runner.addInteraction(point);
        for (const char *c : {"r", "g", "b"}) {
            host.add(k + "cs/" + c);
            host.add(k + "ct/" + c);
        }
        runner.addInteraction(internal(k + "cs", 1, k + "ct"));
    }
    std::vector<Flat::Slot *> sources; // what moves: collected once, so that the driver allocates nothing in the timed frames
    for (auto &[path, slot] : host.slots) {
        const std::string tail = path.substr(path.rfind('/') + 1);
        if (tail == "s" || tail == "px" || tail == "py" || path.find("cs/") != std::string::npos) sources.push_back(&slot);
    }
    std::puts("case,interactions,ns_per_frame,allocations_per_frame");
    for (const bool moving : {false, true}) {
        for (int warm = 0; warm < 4; ++warm) runner.step(1.0 / 60);
        allocations = 0;
        const auto start = std::chrono::steady_clock::now();
        for (int f = 0; f < frames; ++f) {
            if (moving)
                for (std::size_t i = 0; i < sources.size(); ++i) sources[i]->value = (f % 100) + 0.5 * double(i % 3);
            runner.step(1.0 / 60);
        }
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count();
        std::printf("%s,%d,%.0f,%.1f\n", moving ? "moving" : "still", 3 * n, double(ns) / frames, double(allocations) / frames);
    }
    return 0;
}
