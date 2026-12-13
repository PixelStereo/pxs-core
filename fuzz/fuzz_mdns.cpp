#include <pxs/core/mdns/mdns.h>

#include <cstdlib>

// Whatever arrives on port 5353: nothing may crash, a query is answered within the packet it came in, and a name stays within DNS's limits.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    using namespace pxs::core::mdns;
    std::size_t end = 0;
    const auto names = parseQuestions(data, size, &end);
    if (!names.empty() && end > size) std::abort();
    for (const std::string &name : names)
        if (name.size() > 255) std::abort();
    for (const Record &r : parseResponse(data, size))
        if (r.name.size() > 255 || r.target.size() > 255) std::abort();

    Responder responder("instance", "host", {{"_oscjson._tcp", 5000}, {"_osc._udp", 6000}});
    const std::vector<std::uint32_t> addresses{0x7f000001u};
    for (const std::uint16_t port : {std::uint16_t(5353), std::uint16_t(40000)}) {
        const auto answer = responder.answer(data, size, port, addresses, port);
        if (answer && answer->packet.size() > 9000) std::abort(); // a datagram that goes out
    }
    return 0;
}
