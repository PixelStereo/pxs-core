#include <pxs/core/interaction/runner.h>

#include <cstdlib>

// Whatever text arrives as an interaction, a graph or a document: nothing may crash; what is read writes out as text that reads back the
// same, and a document that loads runs a frame against a host that answers everything.
namespace {
using namespace pxs::core;
using namespace pxs::core::interaction;

class AnyHost : public Host
{
public:
    bool info(std::uint64_t, const std::string &, Info *out) const override
    {
        out->choices = {"a", "b"};
        return true;
    }
    bool read(std::uint64_t, const std::string &, double *value) const override
    {
        *value = 0.5;
        return true;
    }
    bool write(std::uint64_t, const std::string &, const Value &) override { return true; }
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const std::string text(reinterpret_cast<const char *>(data), size);

    if (const auto it = interactionFromJson(text)) {
        const auto again = interactionFromJson(toJson(*it));
        if (!again || toJson(*again) != toJson(*it)) std::abort();
    }
    if (const auto graph = graphFromJson(text)) {
        const auto again = graphFromJson(toJson(*graph));
        if (!again || again->nodes.size() != graph->nodes.size() || again->edges.size() != graph->edges.size()) std::abort();
    }
    AnyHost host;
    Runner runner(host);
    if (runner.load(text)) {
        const std::string saved = runner.toJson();
        Runner reopened(host);
        if (!reopened.load(saved) || reopened.toJson() != saved) std::abort();
        Event e;
        e.address = text.substr(0, 16);
        e.value = 1;
        runner.feed(e);
        runner.step(1.0 / 60);
        runner.step(1.0 / 60);
    }
    return 0;
}
