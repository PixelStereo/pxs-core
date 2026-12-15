#include <pxs/core/device/dmx_state.h>

#include <algorithm>
#include <chrono>
#include <iostream>
#include <numeric>
#include <random>

using namespace pxs::core::device;

int main()
{
    std::cout << "fixtures,channels_per_fixture,updates,p50_us,p95_us,p99_us\n";
    for (int width : {8, 32, 512}) {
        Registry registry;
        std::vector<std::pair<std::uint64_t, std::string>> circuits;
        for (int start = 1; start <= 512; start += width) {
            Device d;
            d.kind = Kind::Dmx;
            d.name = "Fixture " + std::to_string(start);
            d.patches = {Patch{7, Direction::Out, 1, start, 1}};
            for (int i = 1; i <= width; ++i) {
                Address a;
                a.path = "/level/" + std::to_string(i);
                a.channel = i;
                d.addresses.push_back(a);
            }
            const auto id = registry.put(d);
            for (const auto &a : d.addresses) circuits.emplace_back(id, a.path);
        }
        DmxState state;
        state.configure(registry, {7});
        DmxState::Frame expected{};
        std::vector<std::size_t> order(512);
        std::iota(order.begin(), order.end(), 0);
        std::mt19937 random(17);
        for (int updates : {512, 51, 5}) {
            std::vector<double> samples;
            for (int frame = 0; frame < 220; ++frame) {
                std::shuffle(order.begin(), order.end(), random);
                const auto start = std::chrono::steady_clock::now();
                for (int i = 0; i < updates; ++i) {
                    const auto &[id, path] = circuits[order[std::size_t(i)]];
                    if (!state.send(id, path, frame)) return 1;
                }
                const auto &bytes = state.render().at({7, 1});
                const auto elapsed = std::chrono::steady_clock::now() - start;
                for (int i = 0; i < updates; ++i) expected[order[std::size_t(i)]] = std::uint8_t(frame);
                if (bytes != expected) return 2;
                if (frame >= 20) samples.push_back(std::chrono::duration<double, std::micro>(elapsed).count());
            }
            std::sort(samples.begin(), samples.end());
            std::cout << 512 / width << ',' << width << ',' << updates << ',' << samples[99] << ',' << samples[189] << ',' << samples[197] << '\n';
        }
    }
}
