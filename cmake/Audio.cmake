# Optional sound card module (pxs-core::audio), through third_party/miniaudio.
set(miniaudio_dir "${CMAKE_CURRENT_SOURCE_DIR}/third_party/miniaudio")
if(NOT EXISTS "${miniaudio_dir}/miniaudio.h")
    message(FATAL_ERROR "miniaudio is missing: run git submodule update --init --recursive")
endif()

pxs_core_module(audio
    SOURCES src/audio.cpp
    HEADERS include/pxs/core/audio/audio.h)
# miniaudio is used inside the library only: nothing of it is in the public header.
target_include_directories(pxs_core_audio SYSTEM PRIVATE "${miniaudio_dir}")
find_package(Threads REQUIRED)
target_link_libraries(pxs_core_audio PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
if(UNIX AND NOT APPLE)
    target_link_libraries(pxs_core_audio PRIVATE m)
endif()
# Every function of miniaudio is static (src/audio.cpp): most are not called
if(MSVC)
    target_compile_options(pxs_core_audio PRIVATE /wd4505)
else()
    target_compile_options(pxs_core_audio PRIVATE -Wno-unused-function)
endif()
