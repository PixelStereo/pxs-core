#include <pxs/core/sequence/document.h>

#include <cstdlib>

// Whatever text arrives as a document of sequences or as one step (the clipboard): nothing may crash, and what is read writes out as text that
// reads back the same, so a show saved is a show opened.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    using namespace pxs::core::sequence;
    const std::string text(reinterpret_cast<const char *>(data), size);

    if (const auto document = documentFromJson(text)) {
        const std::string once = toJson(*document);
        const auto again = documentFromJson(once);
        if (!again || toJson(*again) != once) std::abort();
        std::uint64_t seen = 0;
        for (const Sequence &s : document->sequences) { // an id each, none twice
            if (!s.id) std::abort();
            for (const Sequence &t : document->sequences)
                if (&t != &s && t.id == s.id) std::abort();
            ++seen;
        }
        if (seen != document->sequences.size()) std::abort();
        for (const auto &step : document->sequences.empty() ? std::vector<Step>() : document->sequences[0].steps) (void)resolved(step.fade, document->profiles);
    }
    if (const auto step = stepFromJson(text)) {
        const std::string once = toJson(*step);
        const auto again = stepFromJson(once);
        if (!again || toJson(*again) != once) std::abort();
    }
    return 0;
}
