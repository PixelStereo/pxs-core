// A second, ordinary miniaudio in the same program (as an application that uses it directly compiles one): it links, and
// both work.
#if defined(_WIN32)
#define NOMINMAX
#endif
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_ENGINE
#include <miniaudio.h>

#include <pxs/core/audio/audio.h>

#include "check.h"

int main()
{
    ma_context context;
    const ma_backend silent = ma_backend_null;
    CHECK(ma_context_init(&silent, 1, nullptr, &context) == MA_SUCCESS);
    CHECK(!pxs::core::audio::devices(pxs::core::audio::Direction::Output, nullptr, true).empty());
    ma_context_uninit(&context);
    return pxs_test::finish("audio_two_miniaudio");
}
