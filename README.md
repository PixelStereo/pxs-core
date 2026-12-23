# pxs-core

**Build OSC, MIDI, timecode and DMX apps in a few lines of C++20.**

Expose a fader over OSC, map it to a MIDI controller or a DMX channel, and synchronize playback with SMPTE timecode.
pxs-core runs on macOS, Linux and Windows without Qt.

## Run an OSC fader

Link `pxs-core::app` and run this program. Send an OSC float to `/lights/level` or call `/lights/blackout`
to bring the level to zero. OSCQuery clients can discover the app and inspect the fader's range.

```cpp
#include <pxs/core/app/app.h>
#include <cstdio>

int main()
{
    pxs::core::app::App app("Lights");
    auto &level = app.number("/lights/level", 0.5, 0, 1);
    level.onChange([](double v) { std::printf("Level %.2f\n", v); });
    app.action("/lights/blackout", [&] { level = 0.0; });
    return app.run();
}
```

See [lights.cpp](examples/lights.cpp) for animation, presets and a Ctrl-C handler.

## Map the fader to MIDI and DMX

Add the MIDI and DMX headers listed below and replace the `onChange` callback with this one.
The same value drives MIDI CC 7 on channel 1 and DMX channel 1 in Art-Net universe 0.

```cpp
level.onChange([](double v) {
    using namespace pxs::core;
    auto volume = midi::controlChange(1, 7, v);
    dmx::Frame frame;
    frame.values = {static_cast<std::uint8_t>(v * 255 + 0.5)};
    auto lights = dmx::encode(frame);
    // Write volume to your MIDI port and send lights over UDP to port 6454.
});
```

These calls build packets. Your app handles delivery and any periodic refresh. The DMX encoder fills the
remaining channels with zeros.

## Cue playback with MIDI timecode

To locate a device at ten seconds, convert the position to a full-frame MTC message.
Send the result to your MIDI port. For continuous sync, see the [clock and output router](docs/timecode.md).

```cpp
using namespace pxs::core::timecode;
auto cue = Timecode::fromSeconds(10.0, TcRate::Fps25);
auto locate = mtc::fullFrame(cue);
```

## Guides

Use [pxs-qt](https://github.com/PixelStereo/pxs-qt) for Qt or
[pxs-flutter](https://github.com/PixelStereo/pxs-flutter) for Flutter.

pxs-core does its own networking. `pxs-core::net` serves and consumes OSCQuery, discovery included, on macOS, Linux and
Windows, with no toolkit. The protocols stay apart from the sockets: an application with its own transport (Qt, Dart) links
them without `net`.

| Guide | What it covers |
|---|---|
| [docs/network.md](docs/network.md) | serving a tree, reading another application's, discovery, `pxs-headless` |
| [docs/timecode.md](docs/timecode.md) | SMPTE rates, LTC, MTC, the clock, the router of the outputs |
| [docs/tree.md](docs/tree.md) | the address space: values, nodes, parameters, presets |
| [docs/device-io.md](docs/device-io.md) | devices, endpoints and patches |
| [docs/c-api.md](docs/c-api.md) | the C interface and the Dart package |
| [docs/design.md](docs/design.md) | what belongs here and the rules every module follows |
| [docs/ui-integration.md](docs/ui-integration.md) | proposal: how the shared widgets go into the Qt and Flutter applications |
| [docs/repositories.md](docs/repositories.md) | pxs-core, pxs-qt or pxs-flutter |

## Applications

`apps/` holds three whole applications on pxs-core alone. Each is a library, which the tests run, and a thin program:

| Program | What it does |
|---|---|
| `pxs-timecode-server` | a timecode generated, or followed from MTC, served over OSCQuery and sent as MTC |
| `pxs-dmx-console` | Art-Net and sACN outputs driven by OSC, OSCQuery and MIDI, through filters and mappings, with a master, a blackout and presets that fade |
| `pxs-cue-player` | looks recorded in a cue list, played by GO, by their waits and follows, or by a timecode |

`test/programs.py` runs them as a user does: patches and cue lists kept as project files, edited, opened again, and one application driving
another (a GO, its fade, `pxs-headless link`, the console, the Art-Net packets).

## Targets

| Target | Header | What it does |
|---|---|---|
| `pxs-core::app` | `pxs/core/app/app.h` | an application in a few lines: parameters, actions, animations, interactions (OSC and MIDI to a parameter, through filters), presets, a project file, OSC and OSCQuery served, one frame loop (`examples/lights.cpp`, `apps/`) |
| `pxs-core::osc` | `pxs/core/osc/codec.h` | OSC 1.0 packets (messages, bundles) and address-pattern matching |
| | `pxs/core/osc/names.h` | OSC-safe address segments (`safeName`, `SegmentNamer`, `uniqueSegments`) |
| `pxs-core::dmx` | `pxs/core/dmx/frame.h`, `sources.h`, `output.h` | Art-Net (OpDmx) and sACN (E1.31) frames, the sources of a network merged and synchronized, what an output is (its protocol, destinations, rate, priority) |
| `pxs-core::dmx_net` | `pxs/core/net/dmx_sender.h` | the outputs streamed: universes in, Art-Net and sACN packets out, at a steady rate |
| `pxs-core::websocket` | `pxs/core/websocket/frame.h` | RFC 6455 frames and the handshake accept key |
| `pxs-core::midi` | `pxs/core/midi/message.h` | MIDI channel messages (control change, notes, pitch bend, program change): parse and build |
| `pxs-core::timeline` | `pxs/core/timeline/timeline.h` | timelines: the keys of a curve and their easings, the waves of an oscillator, the transport (once, loop, ping-pong, passes, speed) |
| `pxs-core::sequence` | `pxs/core/sequence/beat_clock.h`, `timing_histogram.h`, `document.h`, `sequencer.h` | the show's musical clock (tempo, bar, tap, external sync, quantize), the timing histograms, the cue lists (steps, groups, timing profiles, their JSON document) and the sequencer that plays them: GO, waits, follows, tracking, one thread, time moved by `advance()` |
| `pxs-core::animation` | `pxs/core/animation/animation.h`, `registry.h` | animations of parameters: curve, oscillator, colour and point tracks, the player, one animation per address |
| `pxs-core::interaction` | `pxs/core/interaction/interaction.h`, `graph.h`, `runner.h` | a value driven by a key, MIDI, OSC, the sound or another value, through filters, directly or through a graph |
| `pxs-core::tree_interaction` | `pxs/core/interaction/bridge.h` | the interactions of a tree: OSC and MIDI messages as events, the tree as what they write |
| `pxs-core::filter` | `pxs/core/filter/filter.h` | filters: a value through a chain of stages, frame by frame (smoothing, shape, timing, triggers, physics: 19 of them, their settings and keys) |
| `pxs-core::physics` | `pxs/core/physics/physics.h` | the physics of a control's numbers: Interpolate and Mass-Spring (attraction, tension, friction, the bounce on the ends) |
| `pxs-core::device` | `pxs/core/device/device.h` | the devices an application drives (OSCQuery, OSC, DMX 8 or 16 bits, MIDI): their addresses and ranges, ids kept across launches, JSON, and what a value is on each wire |
| `pxs-core::value` | `pxs/core/value.h` | `Value`: the closed set of types of the address space (bool, ints, floats, string, vec2/3/4, blob) and its conversions |
| `pxs-core::tree_model` | `pxs/core/tree/model.h`, `bind.h` | local namespace, typed C++ bindings and grouped structural notifications |
| `pxs-core::tree_osc` | `pxs/core/tree/osc_bridge.h` | OSC applied to the model: pattern dispatch, OSC feedback, the two vocabularies of a value |
| `pxs-core::show_control` | `pxs/core/tree/parameter.h`, `preset.h` | parameter policy, presets and playback |
| `pxs-core::tree` | `pxs/core/tree/model.h`, `parameter.h` | the address space: `Tree`, `Node`, `Parameter` (parameters, actions, signals), OSC applied to it, locks, observers; presets (`preset.h`) |
| `pxs-core::timecode` | `pxs/core/timecode/timecode.h`, `clock.h`, `router.h` | SMPTE timecode (24, 25, 29.97 drop frame, 30), LTC and MTC, a clock made here or following what comes in, and the router of the outputs (the MIDI ports and audio devices are the application's) |
| `pxs-core::audio` | `pxs/core/audio/audio.h` | optional (`PXS_CORE_BUILD_AUDIO`): the sound cards of the system through [miniaudio](https://github.com/mackron/miniaudio) (public domain or MIT-0): list the devices, open an input or an output (32-bit float), a lock-free ring between a device's callback and another clock |
| `pxs-core::mdns` | `pxs/core/mdns/mdns.h` | DNS-SD over multicast DNS: the packets, what announces and what finds |
| `pxs-core::oscquery` | `pxs/core/oscquery/description.h`, `answer.h`, `remote.h`, `server.h`, `client.h` | OSCQuery without its sockets: what a tree says of itself as JSON, what a server answers to a request, the tree of a remote device, HTTP and the WebSocket of a server (LISTEN, PATH_ADDED / REMOVED), a client's writes, values and polling |
| `pxs-core::net` | `pxs/core/net/server.h`, `client.h`, `discovery.h`, `loop.h`, `udp.h` | the sockets: an event loop, the OSCQuery server and client, the mDNS announcement and discovery; with it, the `pxs-headless` program |
| `pxs-core::c` | `pxs/c/pxs.h` | the C interface to the wire formats, the tree, filters, interactions and physics (for `dart:ffi` and other runtimes), also as a shared library: [docs/c-api.md](docs/c-api.md) |
| `pxs-core::feed` | `pxs/core/feed/change_feed.h` | header-only observer of changes (the OSC feedback), lock-free, safe to destroy after `ignore` |

```cmake
add_subdirectory(third_party/pxs-core)          # or find_package(pxs-core REQUIRED) after `cmake --install`
target_link_libraries(MyTool PRIVATE pxs-core::osc)
```

```cpp
#include <pxs/core/osc/codec.h>
using namespace pxs::core::osc;

std::vector<Message> in;
if (decode(datagram.data(), datagram.size(), in))     // false: malformed, empty or beyond a limit; `in` untouched
    for (const Message &m : in) { /* m.address, m.types, m.args (std::variant) */ }

Bytes packet = encode(Message{"/mix/level", "f", {0.5f}});
bool hit = match("/mix/*", "/mix/level");
```

## What you can rely on

- **Hostile input is the normal case.** Every decoder checks each length against the room left, bounds its work and
  memory (the limits are named constants in the headers), refuses what is malformed and never reads outside its
  buffer. Failure is all-or-nothing: a refused packet leaves the output as it was.
- **Nothing throws and nothing is global.** The functions are pure; they are safe to call from any thread on distinct
  objects. `TcClock` and `TimecodeRouter` are made to be shared between threads; what `pxs-core::net` calls back is on
  the thread that runs its `Loop`.
- **The wire format is frozen.** `test/golden/vectors.tsv` holds vectors generated from the pxs implementation that
  predates this library. They are never regenerated to make a test pass: a change there is a change of the protocol the
  applications speak, and it is a breaking release (see [docs/design.md](docs/design.md)).
- **Verified three ways:** golden and unit tests, a deterministic hostile-input corpus run under ASan/UBSan, and
  libFuzzer targets (`fuzz/`) seeded from the golden vectors. All run in CI on Linux (GCC, Clang), macOS and Windows
  (MSVC) on runners that have no Qt installed.

## Building and testing

```sh
cmake -S . -B build -DPXS_CORE_SANITIZE=ON -DPXS_CORE_WARNINGS_AS_ERRORS=ON
cmake --build build && ctest --test-dir build --output-on-failure
```

## An application without a user interface

```sh
cmake -S . -B build && cmake --build build
./build/pxs-headless serve --name demo --run --start 10:00:00:00   # a tree with a timecode, on the network
./build/pxs-headless discover
```

See [docs/network.md](docs/network.md).

Options: `PXS_CORE_BUILD_NET` (default on), `PXS_CORE_BUILD_AUDIO` and `PXS_CORE_BUILD_RTMIDI` (default off; each needs its
submodule: `git submodule update --init --recursive`), `PXS_CORE_BUILD_TESTS` (default on when top-level), `PXS_CORE_BUILD_FUZZERS` (clang), `PXS_CORE_INSTALL`,
`PXS_CORE_WARNINGS_AS_ERRORS`, `PXS_CORE_SANITIZE`. Warnings and sanitizers apply to pxs-core's own targets only, never to
a consumer.

## Versions

[Semantic versioning](https://semver.org). Consumers pin commits from `main`; package releases use tags. See
[RELEASING.md](RELEASING.md) and [CHANGELOG.md](CHANGELOG.md).

## License

**Dual-licensed**: the GNU Affero General Public License, version 3 (`LICENSE`), **or** a commercial licence from the
copyright holder under a separate agreement, for products and stores the AGPL does not fit (a closed-source app, the Apple
App Store…). See [LICENSING.md](LICENSING.md); contributions follow [CONTRIBUTING.md](CONTRIBUTING.md).
