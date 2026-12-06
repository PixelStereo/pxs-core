#include <pxs/core/animation/animation.h>

#include <cstdlib>

// Whatever text arrives as an animation or a snapshot: nothing may crash; what is read writes out as text that reads back the same, and an
// animation that is read plays a few frames against a sink that takes everything.
namespace {
using namespace pxs::core;
using namespace pxs::core::animation;

class AnySink : public Sink
{
public:
    bool setNumber(std::uint64_t, const std::string &, double) override { return true; }
    bool setColor(std::uint64_t, const std::string &, const std::array<double, 3> &) override { return true; }
    bool setPoint(std::uint64_t, const std::string &, double, double) override { return true; }
    bool setEvent(std::uint64_t, const std::string &, const timeline::Key &) override { return true; }
    bool currentNumber(std::uint64_t, const std::string &, double *value) const override
    {
        *value = 0.5;
        return true;
    }
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const std::string text(reinterpret_cast<const char *>(data), size);
    if (auto a = animationFromJson(text)) {
        const auto again = animationFromJson(toJson(*a));
        if (!again || toJson(*again) != toJson(*a)) std::abort();
        AnySink sink;
        Player player;
        player.control(*a, timeline::Action::Play, 0, timeline::Loop::Loop, 0, sink);
        for (int i = 0; i < 4; ++i) player.advance(*a, 1.0 / 30, sink);
    }
    if (const auto s = animationSnapshotFromJson(text)) {
        const auto again = animationSnapshotFromJson(snapshotToJson(*s));
        if (!again || snapshotToJson(*again) != snapshotToJson(*s)) std::abort();
    }
    return 0;
}
