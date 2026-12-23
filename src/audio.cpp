// miniaudio is compiled here and nowhere else, every function of it static: an application that compiles its own copy
// (a host application may) links both without duplicate symbols.
#if defined(_WIN32)
#define NOMINMAX  // miniaudio includes windows.h
#define WIN32_LEAN_AND_MEAN
#endif
#define MA_API static
#define ma_atomic_global_lock pxs_core_ma_atomic_global_lock  // the one variable MA_API does not cover
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_GENERATION
#include <miniaudio.h>

#include <pxs/core/audio/audio.h>

#include <algorithm>
#include <cstring>

namespace pxs::core::audio {
namespace {

struct Context {
    ma_context context{};
    bool ok = false;
    Context(bool nullBackend, std::string *error)
    {
        const ma_backend silent = ma_backend_null;
        const ma_result r = ma_context_init(nullBackend ? &silent : nullptr, nullBackend ? 1 : 0, nullptr, &context);
        ok = r == MA_SUCCESS;
        if (!ok && error) *error = std::string("no audio system: ") + ma_result_description(r);
    }
    ~Context()
    {
        if (ok) ma_context_uninit(&context);
    }
    Context(const Context &) = delete;
    Context &operator=(const Context &) = delete;
};

class DeviceStream final : public Stream {
public:
    ~DeviceStream() override
    {
        if (m_open) ma_device_uninit(&m_device);  // returns once the callback has
    }
    static std::unique_ptr<Stream> open(Direction direction, const StreamOptions &options, InputCallback in, OutputCallback out,
                                        std::string *error)
    {
        const bool input = direction == Direction::Input;
        if (options.channels < 0 || options.channels > 32 || options.sampleRate < 8000 || options.sampleRate > 768000
            || (input ? !in : !out)) {
            if (error) *error = "invalid audio stream options";
            return nullptr;
        }
        auto s = std::unique_ptr<DeviceStream>(new DeviceStream);
        s->m_context = std::make_unique<Context>(options.nullBackend, error);
        if (!s->m_context->ok) return nullptr;
        s->m_input = input;
        const ma_device_id *id = nullptr;
        if (!options.device.empty()) {
            const ma_device_info *named = nullptr;
            s->find([&](const ma_device_info &d) { return options.device == d.name; }, named);
            if (named) {
                s->m_named = true;
                s->m_id = named->id;
                id = &s->m_id;
            } else {
                if (error) *error = "audio device not found: " + options.device;
                return nullptr;
            }
        }
        s->m_in = std::move(in);
        s->m_out = std::move(out);
        ma_device_config c = ma_device_config_init(input ? ma_device_type_capture : ma_device_type_playback);
        if (input) {
            c.capture.pDeviceID = id;
            c.capture.format = ma_format_f32;
            c.capture.channels = ma_uint32(options.channels);
        } else {
            c.playback.pDeviceID = id;
            c.playback.format = ma_format_f32;
            c.playback.channels = ma_uint32(options.channels);
        }
        c.sampleRate = ma_uint32(options.sampleRate);
        c.pUserData = s.get();
        c.dataCallback = [](ma_device *d, void *output, const void *samples, ma_uint32 frames) {
            auto *self = static_cast<DeviceStream *>(d->pUserData);
            if (samples && self->m_in) self->m_in(static_cast<const float *>(samples), int(frames), int(d->capture.channels));
            if (output && self->m_out) self->m_out(static_cast<float *>(output), int(frames), int(d->playback.channels));  // miniaudio zeroed it
        };
        ma_result r = ma_device_init(&s->m_context->context, &c, &s->m_device);
        if (r == MA_SUCCESS) {
            s->m_open = true;
            r = ma_device_start(&s->m_device);
        }
        if (r != MA_SUCCESS) {
            if (error) *error = std::string("cannot open the audio device: ") + ma_result_description(r);
            return nullptr;
        }
        return s;
    }
    std::string deviceName() const override { return input() ? m_device.capture.name : m_device.playback.name; }
    bool connected() override
    {
        const ma_device_info *there = nullptr;
        return !m_named || !find([this](const ma_device_info &d) { return ma_device_id_equal(&d.id, &m_id) != 0; }, there) || there;
    }
    int channels() const override { return int(input() ? m_device.capture.channels : m_device.playback.channels); }

private:
    DeviceStream() = default;
    bool input() const { return m_input; }
    // What the system lists now that `wanted` accepts. False: it cannot say
    template <class Wanted> bool find(const Wanted &wanted, const ma_device_info *&found)
    {
        ma_device_info *playback = nullptr, *capture = nullptr;
        ma_uint32 nPlayback = 0, nCapture = 0;
        found = nullptr;
        if (ma_context_get_devices(&m_context->context, &playback, &nPlayback, &capture, &nCapture) != MA_SUCCESS) return false;
        const ma_device_info *list = m_input ? capture : playback;
        for (ma_uint32 i = 0; i < (m_input ? nCapture : nPlayback) && !found; ++i)
            if (wanted(list[i])) found = &list[i];
        return true;
    }
    bool m_input = false;
    bool m_named = false;  // m_id is the device asked for; else the system's default
    ma_device_id m_id{};
    std::unique_ptr<Context> m_context;  // outlives the device
    ma_device m_device{};
    bool m_open = false;
    InputCallback m_in;
    OutputCallback m_out;
};

}  // namespace

std::vector<DeviceInfo> devices(Direction direction, std::string *error, bool nullBackend)
{
    std::vector<DeviceInfo> out;
    Context context(nullBackend, error);
    if (!context.ok) return out;
    ma_device_info *playback = nullptr, *capture = nullptr;
    ma_uint32 nPlayback = 0, nCapture = 0;
    const ma_result r = ma_context_get_devices(&context.context, &playback, &nPlayback, &capture, &nCapture);
    if (r != MA_SUCCESS) {
        if (error) *error = std::string("cannot list the audio devices: ") + ma_result_description(r);
        return out;
    }
    const bool input = direction == Direction::Input;
    const ma_device_info *list = input ? capture : playback;
    for (ma_uint32 i = 0; i < (input ? nCapture : nPlayback); ++i) out.push_back({list[i].name, list[i].isDefault != 0});
    std::stable_partition(out.begin(), out.end(), [](const DeviceInfo &d) { return d.isDefault; });
    return out;
}

std::unique_ptr<Stream> openInput(const StreamOptions &options, InputCallback callback, std::string *error)
{
    return DeviceStream::open(Direction::Input, options, std::move(callback), {}, error);
}

std::unique_ptr<Stream> openOutput(const StreamOptions &options, OutputCallback callback, std::string *error)
{
    return DeviceStream::open(Direction::Output, options, {}, std::move(callback), error);
}

Ring::Ring(int channels, size_t capacityFrames, size_t maxQueuedFrames)
    : m_channels(size_t(std::max(1, channels))), m_capacity(std::max<size_t>(1, capacityFrames)),
      m_maxQueued(std::min(std::max<size_t>(1, maxQueuedFrames), m_capacity)), m_data(m_channels * m_capacity, 0.f)
{
}

size_t Ring::write(const float *samples, size_t frames)
{
    const size_t head = m_head.load(std::memory_order_relaxed);
    const size_t room = m_capacity - (head - m_tail.load(std::memory_order_acquire));
    const size_t n = std::min(frames, room);
    if (n < frames) ++m_overruns;
    for (size_t done = 0; done < n;) {  // in one or two runs
        const size_t at = (head + done) % m_capacity, run = std::min(n - done, m_capacity - at);
        std::memcpy(&m_data[at * m_channels], samples + done * m_channels, run * m_channels * sizeof(float));
        done += run;
    }
    m_head.store(head + n, std::memory_order_release);
    return n;
}

size_t Ring::read(float *samples, size_t frames)
{
    const size_t head = m_head.load(std::memory_order_acquire);
    size_t tail = m_tail.load(std::memory_order_relaxed);
    // A late reader skips the oldest, keeping at least what it asks for
    const size_t keep = std::max(m_maxQueued, std::min(frames, m_capacity));
    if (head - tail > keep) tail = head - keep;
    const size_t n = std::min(frames, head - tail);
    for (size_t done = 0; done < n;) {
        const size_t at = (tail + done) % m_capacity, run = std::min(n - done, m_capacity - at);
        std::memcpy(samples + done * m_channels, &m_data[at * m_channels], run * m_channels * sizeof(float));
        done += run;
    }
    if (n < frames) {
        std::memset(samples + n * m_channels, 0, (frames - n) * m_channels * sizeof(float));
        ++m_underruns;
    }
    m_tail.store(tail + n, std::memory_order_release);
    return n;
}

}  // namespace pxs::core::audio
