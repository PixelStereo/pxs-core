#include <pxs/core/oscquery/client.h>
#include <pxs/core/oscquery/remote.h>

#include <string>

// Whatever a device answers to GET / (a tree, HOST_INFO, a command, a value): nothing may crash, however deep it nests. Run it with a large
// -max_len (the default 4096 bytes cannot nest deeper than a stack allows).
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    using namespace pxs::core;
    const std::string text(reinterpret_cast<const char *>(data), size);

    (void)oscquery::valueAnswer(text);
    oscquery::RemoteTree remote;
    if (remote.load(text)) {
        for (const std::string &path : remote.leaves()) {
            remote.setValueJson(path, text);
            (void)oscquery::remoteNodeJson(remote, path);
        }
    }
    (void)oscquery::parseHostInfo(text, 80);
    (void)oscquery::saysTreeChanged(text);
    return 0;
}
