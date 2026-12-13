#include <pxs/core/device/device.h>
#include <pxs/core/timecode/timecode.h>

#include <cstdlib>
#include <string>

// A device, an endpoint or a timecode read from text: nothing may crash, however it is nested, and what is read writes out and reads back.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    using namespace pxs::core;
    const std::string text(reinterpret_cast<const char *>(data), size);
    if (const auto d = device::fromJson(text)) {
        const std::string out = device::toJson(*d);
        if (!device::fromJson(out)) std::abort();
    }
    if (const auto e = device::endpointFromJson(text)) {
        const std::string out = device::toJson(*e);
        if (!device::endpointFromJson(out)) std::abort();
    }
    for (const auto rate : {timecode::TcRate::Fps24, timecode::TcRate::Fps25, timecode::TcRate::Fps2997Df, timecode::TcRate::Fps30})
        (void)timecode::Timecode::parse(text, rate);
    return 0;
}
