// The ring, and the streams on miniaudio's silent device: no sound card needed.
#include <pxs/core/audio/audio.h>

#include "check.h"

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

using namespace pxs::core::audio;

static void wait(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

static void ring()
{
    Ring ring(2, 8, 4);
    std::vector<float> in(20), out(20, -1.f);
    for (size_t i = 0; i < in.size(); ++i) in[i] = float(i);
    CHECK(ring.write(in.data(), 3) == 3);
    CHECK(ring.read(out.data(), 2) == 2 && out[0] == 0 && out[3] == 3);
    CHECK(ring.read(out.data(), 3) == 1 && out[0] == 4 && out[1] == 5 && out[2] == 0 && ring.underruns() == 1);
    CHECK(ring.write(in.data(), 10) == 8 && ring.overruns() == 1);  // what does not fit is dropped
    // Late: the oldest go, the four newest of the eight queued stay
    CHECK(ring.read(out.data(), 1) == 1 && out[0] == 8 && ring.queued() == 3);
    for (int turn = 0; turn < 50; ++turn) {  // around the end of the buffer
        ring.read(out.data(), 8);
        CHECK(ring.write(in.data(), 3) == 3);
        CHECK(ring.read(out.data(), 3) == 3 && out[0] == 0 && out[5] == 5);
    }
}

static void streams()
{
    CHECK(!devices(Direction::Output, nullptr, true).empty());
    CHECK(!devices(Direction::Input, nullptr, true).empty());
    StreamOptions options;
    options.nullBackend = true;
    std::atomic<int> played{0}, captured{0}, playedChannels{0}, capturedChannels{0};
    std::string error;
    {
        auto out = openOutput(options, [&](float *, int n, int c) { played += n; playedChannels = c; }, &error);
        auto in = openInput(options, [&](const float *, int n, int c) { captured += n; capturedChannels = c; }, &error);
        CHECK(out && in && !out->deviceName().empty());
        CHECK(out && out->channels() == 2 && in && in->channels() == 2);
        CHECK(out && out->connected() && in && in->connected());
        StreamOptions named = options;
        named.device = devices(Direction::Output, nullptr, true).front().name;
        auto byName = openOutput(named, [](float *, int, int) {}, &error);
        CHECK(byName && byName->connected());
        wait(300);
    }
    CHECK(played > 0 && captured > 0);
    CHECK_EQ(playedChannels.load(), 2);
    CHECK_EQ(capturedChannels.load(), 2);
    const int after = played;
    wait(100);
    CHECK(played == after);  // no callback once destroyed

    options.channels = 0;  // the device's own
    std::atomic<int> own{0};
    {
        auto out = openOutput(options, [&](float *, int, int c) { own = c; }, &error);
        CHECK(out && out->channels() > 0);
        wait(200);
        CHECK(out && own == out->channels());
    }

    options.device = "no such device";
    CHECK(!openOutput(options, [](float *, int, int) {}, &error) && !error.empty());
    options.device.clear();
    options.channels = -1;
    CHECK(!openInput(options, [](const float *, int, int) {}, &error));
    options.channels = 33;
    CHECK(!openInput(options, [](const float *, int, int) {}, &error));
}

int main()
{
    ring();
    streams();
    return pxs_test::finish("audio");
}
