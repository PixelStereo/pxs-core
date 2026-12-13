#include <pxs/core/oscquery/client.h>
#include <pxs/core/oscquery/server.h>
#include <pxs/core/tree/model.h>

#include <algorithm>
#include <cstdlib>

// Both ends of an OSCQuery HTTP connection, fed the bytes in pieces of every size (the first byte of the input says how big): nothing may crash,
// and a response past its limit must end as Failed.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    using namespace pxs::core;
    if (size < 2) return 0;
    const std::size_t piece = std::size_t(data[0]) + 1;
    ++data;
    --size;

    oscquery::HttpResponse response;
    for (std::size_t at = 0; at < size; at += piece) response.add(data + at, std::min(piece, size - at));
    response.end();
    if (response.state() == oscquery::HttpResponse::State::Done && response.body().size() > oscquery::kMaxReply) std::abort();

    static tree::Tree tree;
    static const bool once = [] {
        tree.addSignal("/beat", "i");
        tree.addAction("/go", "N", [](const ValueList &) { return true; });
        return true;
    }();
    (void)once;
    oscquery::ServerConnection connection;
    const oscquery::ServerSettings settings;
    for (std::size_t at = 0; at < size; at += piece) {
        const auto in = connection.receive(data + at, std::min(piece, size - at), tree, settings, true);
        if (in.close) break;
    }
    return 0;
}
