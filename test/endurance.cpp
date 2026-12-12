// Repeated real TCP/UDP loopback sessions with dynamic namespace edits.
#include <pxs/core/net/client.h>
#include <pxs/core/net/server.h>
#include <charconv>
#include <cstdio>
#include <cstring>

using namespace pxs::core;
#define REQUIRE(expr) do { if (!(expr)) { std::fprintf(stderr, "cycle %d failed: %s\n", cycles, #expr); return 1; } } while (false)

int main(int argc, char **argv)
{
    int seconds = 86400;
    if (argc > 2) return 2;
    if (argc == 2) {
        const auto end = argv[1] + std::strlen(argv[1]);
        const auto result = std::from_chars(argv[1], end, seconds);
        if (result.ec != std::errc{} || result.ptr != end || seconds < 1) return 2;
    }
    net::Loop loop;
    tree::Tree tree;
    int cycles = 0, received = 0;
    tree.addAction("/tick", "i", [&](const ValueList &values) {
        if (values.size() != 1 || values.front().number() != received + 1) return false;
        ++received;
        return true;
    });
    net::OscService server(loop, tree, "endurance");
    net::ServiceOptions options;
    options.localOnly = true;
    net::OscQueryClient client(loop);
    client.failed = [](const auto &msg) { std::fprintf(stderr, "%s\n", msg.c_str()); };
    const auto start = loop.nowMs();
    auto report = start;
    do {
        REQUIRE(server.start(options));
        client.open("127.0.0.1", server.httpPort());
        REQUIRE(loop.runUntil([&] { return client.state() == net::OscQueryClient::State::Ready && client.pushes(); }, 5000));
        tree.addSignal("/live/position", "ff");
        REQUIRE(loop.runUntil([&] { return client.tree().find("/live/position"); }, 2500));
        for (int i = 0; i < 50; ++i) {
            const int expected = received + 1;
            REQUIRE(client.write("/tick", {expected}));
            REQUIRE(loop.runUntil([&] { return received == expected; }, 1000));
            loop.runOnce(20);
        }
        REQUIRE(tree.remove("/live"));
        REQUIRE(loop.runUntil([&] { return !client.tree().find("/live"); }, 2500));
        client.close();
        server.stop();
        ++cycles;
        REQUIRE(loop.dropped() == 0);
        if (loop.nowMs() >= report) {
            std::printf("elapsed_ms=%lld cycles=%d writes=%d\n", (long long)(loop.nowMs() - start), cycles, received);
            std::fflush(stdout);
            report = loop.nowMs() + 60000;
        }
    } while (loop.nowMs() - start < 1000LL * seconds);
    std::printf("PASS elapsed_ms=%lld cycles=%d writes=%d\n", (long long)(loop.nowMs() - start), cycles, received);
}
