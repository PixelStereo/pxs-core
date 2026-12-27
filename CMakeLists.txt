cmake_minimum_required(VERSION 3.21)
# The version is the tag: the nearest v<x.y.z> reachable from this commit (a release is a tag on main, see RELEASING.md).
execute_process(COMMAND git -C "${CMAKE_CURRENT_SOURCE_DIR}" describe --tags --match "v[0-9]*.[0-9]*.[0-9]*" --abbrev=0
                OUTPUT_VARIABLE PXS_CORE_TAG OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE PXS_CORE_TAG_RESULT)
if(NOT PXS_CORE_TAG_RESULT EQUAL 0)
  message(WARNING "pxs-core: no v<x.y.z> tag is reachable from this source; the version is 0.0.0")
  set(PXS_CORE_TAG "v0.0.0")
endif()
string(REGEX REPLACE "^v" "" PXS_CORE_VERSION_TEXT "${PXS_CORE_TAG}")
project(pxs-core VERSION ${PXS_CORE_VERSION_TEXT} LANGUAGES CXX
        DESCRIPTION "Wire formats, OSCQuery and timecode shared by Pixel Stereo applications (no Qt)")

# A parent that already pulled pxs-core in (pxs-qt, then an application that also adds it directly) must not define the
# targets twice.
if(TARGET pxs-core::osc)
    return()
endif()

# Apple ld resolves archive references regardless of order. Let CMake emit
# each archive once and preserve the first occurrence when supported.
if(APPLE AND POLICY CMP0156)
    cmake_policy(SET CMP0156 NEW)
    if(POLICY CMP0179)
        cmake_policy(SET CMP0179 NEW)
    endif()
endif()

option(PXS_CORE_BUILD_TESTS "Build the pxs-core tests" ${PROJECT_IS_TOP_LEVEL})
option(PXS_CORE_BUILD_FUZZERS "Build the libFuzzer targets (clang)" OFF)
option(PXS_CORE_INSTALL "Install pxs-core and its CMake package" ${PROJECT_IS_TOP_LEVEL})
option(PXS_CORE_WARNINGS_AS_ERRORS "Treat warnings of pxs-core's own sources as errors (CI)" OFF)
option(PXS_CORE_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer (GCC, Clang)" OFF)

option(PXS_CORE_BUILD_AUDIO "Build pxs-core::audio, the sound cards (third_party/miniaudio)" OFF)
option(PXS_CORE_BUILD_RTMIDI "Build the bundled native MIDI backend for source-tree consumers" OFF)
if(PXS_CORE_BUILD_RTMIDI)
    include(cmake/RtMidi.cmake)
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

configure_file(include/pxs/core/version.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/pxs/core/version.h @ONLY)

# Warnings and sanitizers apply to pxs-core's own targets only, never to a consumer (they are PRIVATE).
if(PXS_CORE_BUILD_FUZZERS AND NOT MSVC)
    # What the instrumented libraries need from any program that links them (the tools, the tests)
    add_link_options(-fsanitize=address,undefined,float-cast-overflow)
endif()

function(pxs_core_harden target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- $<$<BOOL:${PXS_CORE_WARNINGS_AS_ERRORS}>:/WX>)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow
                               $<$<BOOL:${PXS_CORE_WARNINGS_AS_ERRORS}>:-Werror>)
        if(PXS_CORE_BUILD_FUZZERS)
            # The libraries themselves are instrumented (coverage for libFuzzer, the sanitizers), not only the drivers
            target_compile_options(${target} PRIVATE -fsanitize=fuzzer-no-link,address,undefined,float-cast-overflow
                                   -fno-sanitize-recover=undefined,float-cast-overflow -fno-omit-frame-pointer)
        endif()
        if(PXS_CORE_SANITIZE)
            target_compile_options(${target} PRIVATE -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=undefined,float-cast-overflow
                                   -fno-omit-frame-pointer)
            target_link_options(${target} PRIVATE -fsanitize=address,undefined,float-cast-overflow)
        endif()
    endif()
endfunction()

# One static library per module; every module is independent except for the shared build-time version header.
function(pxs_core_module name)
    cmake_parse_arguments(M "" "" "SOURCES;HEADERS" ${ARGN})
    add_library(pxs_core_${name} STATIC ${M_SOURCES} ${M_HEADERS})
    add_library(pxs-core::${name} ALIAS pxs_core_${name})
    set_target_properties(pxs_core_${name} PROPERTIES EXPORT_NAME ${name} POSITION_INDEPENDENT_CODE ON
                          CXX_EXTENSIONS OFF)
    target_compile_features(pxs_core_${name} PUBLIC cxx_std_20)
    target_include_directories(pxs_core_${name} PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
    pxs_core_harden(pxs_core_${name})
endfunction()

pxs_core_module(osc
    SOURCES src/osc_codec.cpp src/osc_names.cpp
    HEADERS include/pxs/core/osc/codec.h include/pxs/core/osc/names.h)
pxs_core_module(signal
    SOURCES src/signal_test_signal.cpp
    HEADERS include/pxs/core/signal/test_signal.h)
pxs_core_module(dmx
    SOURCES src/dmx_frame.cpp src/dmx_sources.cpp src/dmx_output.cpp
    HEADERS include/pxs/core/dmx/frame.h include/pxs/core/dmx/sources.h include/pxs/core/dmx/output.h)
target_include_directories(pxs_core_dmx SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
pxs_core_module(websocket
    SOURCES src/websocket_frame.cpp src/detail/sha1.cpp
    HEADERS include/pxs/core/websocket/frame.h src/detail/sha1.h src/detail/base64.h)
target_include_directories(pxs_core_websocket PRIVATE src)

pxs_core_module(value
    SOURCES src/value.cpp
    HEADERS include/pxs/core/value.h)

pxs_core_module(tree_model
    SOURCES src/tree.cpp src/tree_structure.cpp src/tree_bind.cpp
    HEADERS include/pxs/core/tree/model.h include/pxs/core/tree/bind.h include/pxs/core/tree/display_range.h)
target_link_libraries(pxs_core_tree_model PUBLIC pxs-core::value)

pxs_core_module(tree_osc
    SOURCES src/tree_dispatch.cpp src/tree_osc_bridge.cpp
    HEADERS include/pxs/core/tree/osc_bridge.h)
target_include_directories(pxs_core_tree_osc SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_link_libraries(pxs_core_tree_osc PUBLIC pxs-core::tree_model pxs-core::osc)

pxs_core_module(show_control
    SOURCES src/tree_parameter.cpp src/tree_parameter_binding.cpp src/tree_preset.cpp
    src/tree_preset_library.cpp
    HEADERS include/pxs/core/tree/parameter.h include/pxs/core/tree/preset.h include/pxs/core/tree/preset_library.h)
target_include_directories(pxs_core_show_control SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_link_libraries(pxs_core_show_control PUBLIC pxs-core::tree_model pxs-core::feed PRIVATE pxs-core::timeline)

add_library(pxs_core_tree INTERFACE)
add_library(pxs-core::tree ALIAS pxs_core_tree)
set_target_properties(pxs_core_tree PROPERTIES EXPORT_NAME tree)
target_link_libraries(pxs_core_tree INTERFACE pxs-core::tree_osc pxs-core::show_control)


pxs_core_module(midi
    SOURCES src/midi_message.cpp
    HEADERS include/pxs/core/midi/message.h)

# The MIDI ports of the machine and the inputs to listen to. They need an RtMidi: the bundled one (PXS_CORE_BUILD_RTMIDI) or the
# application's own, named before add_subdirectory with set(PXS_CORE_RTMIDI_TARGET <target>). Without one the module still builds, and
# `available()` is false.
find_package(Threads REQUIRED)
pxs_core_module(midi_ports
    SOURCES src/midi_ports.cpp
    HEADERS include/pxs/core/midi/ports.h)
target_link_libraries(pxs_core_midi_ports PUBLIC pxs-core::midi Threads::Threads)
if(NOT PXS_CORE_RTMIDI_TARGET AND TARGET pxs-core::rtmidi)
    set(PXS_CORE_RTMIDI_TARGET pxs-core::rtmidi)
endif()
if(PXS_CORE_RTMIDI_TARGET)
    target_link_libraries(pxs_core_midi_ports PUBLIC ${PXS_CORE_RTMIDI_TARGET})
    target_compile_definitions(pxs_core_midi_ports PRIVATE PXS_CORE_HAS_RTMIDI)
endif()

# The controls of a page an operator plays (a slider, a switch, a pad…), their JSON, the filters of a tile and their run
pxs_core_module(controls
    SOURCES src/controls_control.cpp src/controls_filters.cpp src/controls_list.cpp src/controls_hub.cpp
    HEADERS include/pxs/core/controls/control.h include/pxs/core/controls/list.h include/pxs/core/controls/hub.h include/pxs/core/controls/filter_runner.h include/pxs/core/controls/motion.h)
target_link_libraries(pxs_core_controls PUBLIC pxs-core::interaction pxs-core::physics pxs-core::filter pxs-core::timeline pxs-core::show_control pxs-core::websocket)
target_include_directories(pxs_core_controls SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_include_directories(pxs_core_controls PRIVATE src)

# Timelines: curves, oscillators and their transport (the logic; what they drive and how they are edited is the application's)
pxs_core_module(timeline
    SOURCES src/timeline.cpp
    HEADERS include/pxs/core/timeline/timeline.h)
target_link_libraries(pxs_core_timeline PUBLIC pxs-core::value) # the arguments an action key sends

# Filters: a value through a chain of stages, frame by frame (smoothing, shape, timing, triggers). The logic; where the value comes from,
# where it goes and how the chain is saved and edited is the application's
pxs_core_module(filter
    SOURCES src/filter.cpp
    HEADERS include/pxs/core/filter/filter.h)
target_link_libraries(pxs_core_filter PUBLIC pxs-core::timeline pxs-core::physics)

# Interactions: a value driven from outside or by another value, through filters, to one target or (the graph) several; their JSON and
# the runner that steps them each frame. The logic; where the values are, how they are written and how they are edited is the application's
pxs_core_module(interaction
    SOURCES src/interaction.cpp src/interaction_json.cpp src/interaction_graph.cpp src/interaction_host.cpp src/interaction_runner.cpp
            src/interaction_runner_step.cpp src/interaction_runner_graph.cpp src/interaction_describe.cpp
    HEADERS include/pxs/core/interaction/interaction.h include/pxs/core/interaction/onset.h include/pxs/core/interaction/graph.h
            include/pxs/core/interaction/runner.h include/pxs/core/interaction/onset_analysis.h include/pxs/core/interaction/describe.h src/interaction_json.h)
target_include_directories(pxs_core_interaction SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_link_libraries(pxs_core_interaction PUBLIC pxs-core::filter pxs-core::value pxs-core::feed)

# The interactions of an application whose values are a tree: OSC and MIDI messages as events, the tree as the Host
pxs_core_module(tree_interaction
    SOURCES src/interaction_bridge.cpp
    HEADERS include/pxs/core/interaction/bridge.h)
target_include_directories(pxs_core_tree_interaction SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_link_libraries(pxs_core_tree_interaction PUBLIC pxs-core::interaction pxs-core::tree pxs-core::midi pxs-core::osc)

# Animations: numbers drawn over time (keys or an oscillator, through filters) and written into an application's parameters: the model,
# its JSON and the player. The logic; where the numbers are and how they are edited is the application's
pxs_core_module(animation
    SOURCES src/animation.cpp src/animation_json.cpp src/animation_player.cpp src/animation_registry.cpp src/animation_host.cpp
    HEADERS include/pxs/core/animation/animation.h include/pxs/core/animation/registry.h include/pxs/core/animation/host.h include/pxs/core/animation/signal_span.h)
target_include_directories(pxs_core_animation SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_include_directories(pxs_core_animation PRIVATE src)
target_link_libraries(pxs_core_animation PUBLIC pxs-core::timeline pxs-core::interaction pxs-core::value pxs-core::show_control)

# Sequences: the show's musical clock and the timing histograms the cue clock reports with. The logic; what a step recalls and drives is the
# application's
pxs_core_module(sequence
    SOURCES src/beat_clock.cpp src/timing_histogram.cpp src/sequence_document.cpp src/sequencer.cpp src/sequencer_play.cpp
    HEADERS include/pxs/core/sequence/beat_clock.h include/pxs/core/sequence/timing_histogram.h include/pxs/core/sequence/document.h
            include/pxs/core/sequence/sequencer.h include/pxs/core/sequence/edit.h include/pxs/core/sequence/clock_follower.h
            include/pxs/core/sequence/library.h include/pxs/core/sequence/simplify.h)
target_include_directories(pxs_core_sequence SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_include_directories(pxs_core_sequence PRIVATE src)
target_link_libraries(pxs_core_sequence PUBLIC pxs-core::feed pxs-core::timeline pxs-core::show_control)

pxs_core_module(scenario SOURCES src/scenario.cpp HEADERS include/pxs/core/scenario/scenario.h)
# A show as it is saved: its timelines, its cues, its rules
pxs_core_module(scenario_document SOURCES src/scenario_document.cpp HEADERS include/pxs/core/scenario/document.h)
target_include_directories(pxs_core_scenario_document SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_include_directories(pxs_core_scenario_document PRIVATE src)
target_link_libraries(pxs_core_scenario_document PUBLIC pxs-core::scenario pxs-core::animation pxs-core::sequence pxs-core::show_control)
pxs_core_module(scenario_runtime SOURCES src/scenario_runtime.cpp HEADERS include/pxs/core/scenario/runtime.h)
target_link_libraries(pxs_core_scenario_runtime PUBLIC pxs-core::scenario_document)

# Physics: a control's numbers moved by the hand (Interpolate, Mass-Spring), frame by frame
pxs_core_module(physics
    SOURCES src/physics.cpp
    HEADERS include/pxs/core/physics/physics.h)

# Devices: what an application drives (OSCQuery, OSC, DMX 8 / 16 bits, MIDI), their ids, their JSON and what a value is on their wire.
# The sockets, the outputs and the ports are the platform's. Patching (where a device is connected, endpoints made and let go for it) and
# routing (where a value goes, what is muted; what a received one is for) are decided here too, over a Store the platform implements
pxs_core_module(device
    SOURCES src/device.cpp src/device_wire.cpp src/device_json.cpp src/device_registry.cpp src/device_store.cpp
            src/device_patching.cpp src/device_routing.cpp src/device_inputs.cpp src/device_dmx_board.cpp
    HEADERS include/pxs/core/device/dmx_state.h include/pxs/core/device/dmx_board.h include/pxs/core/device/device.h include/pxs/core/device/store.h include/pxs/core/device/patching.h
            include/pxs/core/device/routing.h include/pxs/core/device/inputs.h)
target_include_directories(pxs_core_device SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_link_libraries(pxs_core_device PUBLIC pxs-core::osc pxs-core::midi pxs-core::dmx)
# The MIDI ports of their endpoints, opened, listened to and taken back
pxs_core_module(device_midi SOURCES src/device_midi_ports.cpp HEADERS include/pxs/core/device/midi_ports.h)
target_link_libraries(pxs_core_device_midi PUBLIC pxs-core::device pxs-core::midi_ports)

# Widgets without a toolkit: their state, interaction, geometry and drawing commands. The host paints the commands and sends the events
# (include/pxs/ui). No other module depends on it, and it needs no graphics library.
option(PXS_CORE_BUILD_UI "Build pxs-core::ui, the shared widgets" ON)
if(PXS_CORE_BUILD_UI)
    pxs_core_module(ui
        SOURCES src/ui/theme.cpp src/ui/draw.cpp src/ui/controls.cpp src/ui/paint.cpp src/ui/values.cpp src/ui/choices.cpp src/ui/multi.cpp src/ui/play.cpp src/ui/color.cpp src/ui/surface.cpp src/ui/look.h src/ui/arrows.h
        HEADERS include/pxs/ui/geometry.h include/pxs/ui/theme.h include/pxs/ui/draw.h include/pxs/ui/controls.h include/pxs/ui/values.h include/pxs/ui/choices.h include/pxs/ui/multi.h include/pxs/ui/play.h include/pxs/ui/color.h include/pxs/ui/surface.h)
    target_link_libraries(pxs_core_ui PUBLIC pxs-core::timeline pxs-core::physics)
endif()

# The graphical demo of the widgets, on request: the only target that needs SDL3 and cairo
option(PXS_CORE_BUILD_WIDGETS_DEMO "Build pxs_example_widgets (needs SDL3 and cairo)" OFF)
if(PXS_CORE_BUILD_WIDGETS_DEMO)
    if(NOT PXS_CORE_BUILD_UI)
        message(FATAL_ERROR "PXS_CORE_BUILD_WIDGETS_DEMO needs PXS_CORE_BUILD_UI")
    endif()
    add_subdirectory(examples/widgets)
endif()

# The C interface (a Flutter application through dart:ffi, another language's runtime): every module behind plain functions. The static
# library always; a shared one (libpxs_c) on request, with only the pxs_* functions exported.
set(PXS_C_SOURCES
    src/c/core.cpp src/c/osc.cpp src/c/tree.cpp src/c/dmx.cpp src/c/midi.cpp
    src/c/filter.cpp src/c/physics.cpp src/c/websocket.cpp src/c/interaction.cpp src/c/controls.cpp)
if(PXS_CORE_BUILD_UI)
    list(APPEND PXS_C_SOURCES src/c/ui.cpp)
endif()
add_library(pxs_core_c STATIC ${PXS_C_SOURCES} include/pxs/c/pxs.h)
add_library(pxs-core::c ALIAS pxs_core_c)
set_target_properties(pxs_core_c PROPERTIES EXPORT_NAME c POSITION_INDEPENDENT_CODE ON CXX_EXTENSIONS OFF)
target_compile_features(pxs_core_c PUBLIC cxx_std_20)
target_include_directories(pxs_core_c PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_include_directories(pxs_core_c PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(pxs_core_c PUBLIC pxs-core::tree pxs-core::oscquery pxs-core::dmx pxs-core::midi pxs-core::websocket pxs-core::osc pxs-core::value pxs-core::filter pxs-core::interaction pxs-core::physics pxs-core::controls)
if(PXS_CORE_BUILD_UI)
    target_link_libraries(pxs_core_c PUBLIC pxs-core::ui)
endif()
target_include_directories(pxs_core_c SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
pxs_core_harden(pxs_core_c)
option(PXS_CORE_BUILD_SHARED_C "Also build libpxs_c, the C interface as a shared library (for dart:ffi, Android, desktop)" OFF)
if(PXS_CORE_BUILD_SHARED_C)
    add_library(pxs_c SHARED ${PXS_C_SOURCES} include/pxs/c/pxs.h)
    set_target_properties(pxs_c PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON CXX_EXTENSIONS OFF)
    target_compile_features(pxs_c PUBLIC cxx_std_20)
    target_compile_definitions(pxs_c PUBLIC PXS_C_SHARED PRIVATE PXS_C_BUILDING)
    target_include_directories(pxs_c PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
    target_include_directories(pxs_c PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
    target_link_libraries(pxs_c PRIVATE pxs-core::tree pxs-core::oscquery pxs-core::dmx pxs-core::midi pxs-core::websocket pxs-core::osc pxs-core::value pxs-core::filter pxs-core::interaction pxs-core::physics pxs-core::controls)
    if(PXS_CORE_BUILD_UI)
        target_link_libraries(pxs_c PRIVATE pxs-core::ui)
    endif()
    target_include_directories(pxs_c SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
    pxs_core_harden(pxs_c)
    # Only the pxs_* functions are exported, not the C++ of the modules behind them
    if(APPLE)
        target_link_options(pxs_c PRIVATE -Wl,-exported_symbols_list,${CMAKE_CURRENT_SOURCE_DIR}/src/pxs_c.exp)
    elseif(UNIX)
        target_link_options(pxs_c PRIVATE -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/pxs_c.map)
    endif()
endif()

# SMPTE timecode: the values, LTC and MTC on the wire, a clock, and the router of the outputs (the MIDI ports and audio devices are the
# application's)
pxs_core_module(timecode
    SOURCES src/timecode.cpp src/timecode_clock.cpp src/timecode_router.cpp
    HEADERS include/pxs/core/timecode/timecode.h include/pxs/core/timecode/clock.h include/pxs/core/timecode/router.h)
find_package(Threads REQUIRED)
target_link_libraries(pxs_core_timecode PUBLIC Threads::Threads)
if(WIN32)
    target_link_libraries(pxs_core_timecode PRIVATE winmm)
endif()

# DNS-SD over multicast DNS: the packets, what announces and what finds. No socket.
pxs_core_module(mdns
    SOURCES src/mdns.cpp
    HEADERS include/pxs/core/mdns/mdns.h)

# OSCQuery without its sockets: what a server and a client say and understand over HTTP, WebSocket and OSC
pxs_core_module(oscquery
    SOURCES src/oscquery_description.cpp src/oscquery_answer.cpp src/oscquery_remote.cpp src/oscquery_server.cpp src/oscquery_client.cpp
    HEADERS include/pxs/core/oscquery/description.h include/pxs/core/oscquery/answer.h include/pxs/core/oscquery/remote.h
            include/pxs/core/oscquery/server.h include/pxs/core/oscquery/client.h)
target_include_directories(pxs_core_oscquery SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_link_libraries(pxs_core_oscquery PUBLIC pxs-core::tree pxs-core::websocket pxs-core::osc)

# The sockets, for an application without a toolkit: an event loop, the OSCQuery server and client, the mDNS announcement and
# discovery. Everything above is pure; this one uses the platform's API (POSIX sockets on macOS and Linux, Winsock on Windows).
option(PXS_CORE_BUILD_NET "Build pxs-core::net (sockets) and the pxs-headless program" ON)
if(PXS_CORE_BUILD_NET)
    pxs_core_module(net
        SOURCES src/net/loop.cpp src/net/server.cpp src/net/client.cpp src/net/discovery.cpp src/net/udp.cpp
        HEADERS include/pxs/core/net/loop.h include/pxs/core/net/server.h include/pxs/core/net/client.h
                include/pxs/core/net/discovery.h include/pxs/core/net/udp.h src/net/interfaces.h src/net/socket.h)
    find_package(Threads REQUIRED)
    target_link_libraries(pxs_core_net PUBLIC pxs-core::oscquery pxs-core::mdns Threads::Threads)
    if(WIN32)
        target_link_libraries(pxs_core_net PRIVATE ws2_32 iphlpapi)
    endif()

    # The DMX outputs of an application streamed (Art-Net, sACN)
    pxs_core_module(dmx_net SOURCES src/net/dmx_receiver.cpp src/net/dmx_sender.cpp
                    HEADERS include/pxs/core/net/dmx_receiver.h include/pxs/core/net/dmx_sender.h)
    target_link_libraries(pxs_core_dmx_net PUBLIC pxs-core::net pxs-core::dmx pxs-core::timecode)

    # An application in a few lines: what it declares, animates and keeps, on the network (include/pxs/core/app/app.h)
    pxs_core_module(app
        SOURCES src/app.cpp src/app_file.cpp
        HEADERS include/pxs/core/app/app.h include/pxs/core/app/file.h include/pxs/core/frame_clock.h)
    target_include_directories(pxs_core_app SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
    target_link_libraries(pxs_core_app PUBLIC pxs-core::net pxs-core::animation pxs-core::tree pxs-core::timeline pxs-core::feed pxs-core::tree_interaction)
    add_executable(pxs-example-lights examples/lights.cpp)
    target_link_libraries(pxs-example-lights PRIVATE pxs-core::app)
    pxs_core_harden(pxs-example-lights)
    add_executable(pxs-example-lights-lowlevel examples/lights_lowlevel.cpp)
    target_link_libraries(pxs-example-lights-lowlevel PRIVATE pxs-core::app)
    pxs_core_harden(pxs-example-lights-lowlevel)

    # An application without a user interface, on pxs-core alone: serve, browse, discover, run a timecode
    # Its timecode server is one of the applications of apps/, which the tests run too
    add_subdirectory(apps)
    add_executable(pxs-headless tools/pxs_headless.cpp)
    if(MSVC)
        target_sources(pxs-headless PRIVATE apps/common/utf8.manifest)
    endif()
    target_link_libraries(pxs-headless PRIVATE pxs_app_timecode_server)
    target_include_directories(pxs-headless SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
    pxs_core_harden(pxs-headless)
endif()

# The sound cards, on request (third_party/miniaudio)
if(PXS_CORE_BUILD_AUDIO)
    include(cmake/Audio.cmake)
endif()

# Header-only: the observer of changes (the OSC feedback).
find_package(Threads REQUIRED)
add_library(pxs_core_feed INTERFACE)
add_library(pxs-core::feed ALIAS pxs_core_feed)
set_target_properties(pxs_core_feed PROPERTIES EXPORT_NAME feed)
target_compile_features(pxs_core_feed INTERFACE cxx_std_20)
target_include_directories(pxs_core_feed INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(pxs_core_feed INTERFACE Threads::Threads)

if(PXS_CORE_BUILD_TESTS)
    enable_language(C) # the C interface's header is compiled as C as well
    enable_testing()
    add_subdirectory(test)
endif()
if(PXS_CORE_BUILD_FUZZERS)
    add_subdirectory(fuzz)
endif()

if(PXS_CORE_INSTALL)
    if(TARGET pxs_core_net)
        install(TARGETS pxs-headless RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
        install(TARGETS pxs_core_net pxs_core_dmx_net pxs_core_app EXPORT pxs-core-targets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    endif()
    if(TARGET pxs_core_audio)
        install(TARGETS pxs_core_audio EXPORT pxs-core-targets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    endif()
    if(TARGET pxs_core_rtmidi AND TARGET pxs_core_midi_ports)
        install(TARGETS pxs_core_rtmidi EXPORT pxs-core-targets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    endif()
    install(TARGETS pxs_core_osc pxs_core_dmx pxs_core_websocket pxs_core_midi pxs_core_midi_ports pxs_core_controls pxs_core_timeline pxs_core_filter pxs_core_interaction pxs_core_tree_interaction pxs_core_animation pxs_core_sequence pxs_core_scenario pxs_core_scenario_document pxs_core_scenario_runtime pxs_core_physics pxs_core_signal pxs_core_device pxs_core_device_midi pxs_core_feed pxs_core_mdns pxs_core_oscquery pxs_core_timecode pxs_core_value pxs_core_tree_model pxs_core_tree_osc pxs_core_show_control pxs_core_tree pxs_core_c EXPORT pxs-core-targets
            ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    if(TARGET pxs_core_ui)
        install(TARGETS pxs_core_ui EXPORT pxs-core-targets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    endif()
    install(DIRECTORY include/pxs DESTINATION ${CMAKE_INSTALL_INCLUDEDIR} FILES_MATCHING PATTERN "*.h")
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/generated/pxs/core/version.h
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/pxs/core)
    install(EXPORT pxs-core-targets NAMESPACE pxs-core:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pxs-core)
    configure_package_config_file(cmake/pxs-core-config.cmake.in ${CMAKE_CURRENT_BINARY_DIR}/pxs-core-config.cmake
                                  INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pxs-core)
    write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/pxs-core-config-version.cmake
                                     VERSION ${PROJECT_VERSION} COMPATIBILITY SameMinorVersion)
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/pxs-core-config.cmake
                  ${CMAKE_CURRENT_BINARY_DIR}/pxs-core-config-version.cmake
            DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pxs-core)
endif()
