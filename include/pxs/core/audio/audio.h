// Live audio: the sound cards of the system, through miniaudio (compiled in; nothing to install). Samples are interleaved
// 32-bit float. On macOS and iOS the application asks for the microphone permission itself.
#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace pxs::core::audio {

enum class Direction { Input, Output };

struct DeviceInfo {
    std::string name{};
    bool isDefault = false;
};
// The default one first. `nullBackend`: miniaudio's silent device, for tests and machines without a sound card.
std::vector<DeviceInfo> devices(Direction direction, std::string *error = nullptr, bool nullBackend = false);

struct StreamOptions {
    std::string device{}; // DeviceInfo::name; empty: the system's default
    int sampleRate = 48000;
    int channels = 2;  // 1 to 32, the device's channels are mixed to this; 0: the device's own (see Stream::channels)
    bool nullBackend = false;
};

// Running from its creation to its destruction. The callback runs in the device's thread (it must not block, allocate or
// destroy the stream), may run before the open function has returned, and has returned when the destructor has.
class Stream {
public:
    virtual ~Stream() = default;
    virtual std::string deviceName() const = 0;
    virtual int channels() const = 0;  // what the callback gets
    // Asks the system: false once the device named in the options is gone (unplugged). The stream does not come back with it: open
    // another one. Always true for the system's default, which the system replaces itself.
    virtual bool connected() = 0;
};
using InputCallback = std::function<void(const float *samples, int frames, int channels)>;
using OutputCallback = std::function<void(float *samples, int frames, int channels)>;  // `samples` arrives silent
std::unique_ptr<Stream> openInput(const StreamOptions &options, InputCallback callback, std::string *error = nullptr);
std::unique_ptr<Stream> openOutput(const StreamOptions &options, OutputCallback callback, std::string *error = nullptr);

// Between one writing thread and one reading thread, without locks: what links a device's callback to code that runs on
// another clock. `maxQueued`: above it the reader skips the oldest frames, so that the delay stays short.
class Ring {
public:
    Ring(int channels, size_t capacityFrames, size_t maxQueuedFrames);
    // Frames taken; what does not fit is dropped (counted as overrun).
    size_t write(const float *samples, size_t frames);
    // Fills `frames`, with silence where nothing came yet (counted as underrun). Gives the frames really read.
    size_t read(float *samples, size_t frames);
    size_t queued() const { return m_head.load() - m_tail.load(); }
    unsigned long long overruns() const { return m_overruns.load(); }
    unsigned long long underruns() const { return m_underruns.load(); }

private:
    const size_t m_channels;
    const size_t m_capacity;
    const size_t m_maxQueued;
    std::vector<float> m_data;
    std::atomic<size_t> m_head{0}, m_tail{0};  // frames written, frames read
    std::atomic<unsigned long long> m_overruns{0}, m_underruns{0};
};

}  // namespace pxs::core::audio
