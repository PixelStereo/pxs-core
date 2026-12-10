# pxs-core

Portable C++17 building blocks shared by Pixel Stereo applications: the **wire formats** they speak and the address
space and timecode behind them, with no Qt. A command-line tool, a microcontroller gateway or a server can link
`pxs-core` without pulling a GUI toolkit; the Qt applications use the same code through the adapters of
[pxs-qt](https://github.com/PixelStereo/pxs-qt).

pxs-core does its own networking: with `pxs-core::net`, an application serves and consumes OSCQuery, discovery included,
with no toolkit. The protocols stay apart from the sockets, so that an application with its own transport (Qt, Dart) links
them without `net`. `net` is written for POSIX (macOS, Linux); Windows is not supported yet.

| Target | Header | What it does |
|---|---|---|
| `pxs-core::osc` | `pxs/core/osc/codec.h` | OSC 1.0 packets (messages, bundles) and address-pattern matching |
| | `pxs/core/osc/names.h` | OSC-safe address segments (`safeName`, `SegmentNamer`, `uniqueSegments`) |
| `pxs-core::dmx` | `pxs/core/dmx/frame.h` | Art-Net (OpDmx) and sACN (E1.31) frames |
| `pxs-core::websocket` | `pxs/core/websocket/frame.h` | RFC 6455 frames and the handshake accept key |
| `pxs-core::midi` | `pxs/core/midi/message.h` | MIDI channel messages (control change, notes, pitch bend, program change): parse and build |
| `pxs-core::timeline` | `pxs/core/timeline/timeline.h` | timelines: the keys of a curve and their easings, the waves of an oscillator, the transport (once, loop, ping-pong, passes, speed) |
| `pxs-core::filter` | `pxs/core/filter/filter.h` | filters: a value through a chain of stages, frame by frame (smoothing, shape, timing, triggers, physics: 19 of them, their settings and keys) |
| `pxs-core::physics` | `pxs/core/physics/physics.h` | the physics of a control's numbers: Interpolate and Mass-Spring (attraction, tension, friction, the bounce on the ends) |
| `pxs-core::device` | `pxs/core/device/device.h` | the devices an application drives (OSCQuery, OSC, DMX 8 or 16 bits, MIDI): their addresses and ranges, ids kept across launches, JSON, and what a value is on each wire |
| `pxs-core::value` | `pxs/core/value.h` | `Value`: the closed set of types of the address space (bool, ints, floats, string, vec2/3/4, blob) and its conversions |
| `pxs-core::tree` | `pxs/core/tree/tree.h`, `parameter.h` | the address space: `Tree`, `Node`, `Parameter` (parameters, actions, signals), OSC applied to it, locks, observers; the OSCQuery JSON of a tree (`oscquery.h`) presets (`preset.h`) and what an OSCQuery server answers to a request (`oscquery_server.h`) |
| `pxs-core::timecode` | `pxs/core/timecode/timecode.h`, `clock.h`, `router.h` | SMPTE timecode (24, 25, 29.97 drop frame, 30), LTC and MTC, a clock made here or following what comes in, and the router of the outputs (the MIDI ports and audio devices are the application's) |
| `pxs-core::mdns` | `pxs/core/mdns/mdns.h` | DNS-SD over multicast DNS: the packets, what announces and what finds |
| `pxs-core::oscquery` | `pxs/core/oscquery/server.h`, `client.h` | OSCQuery without its sockets: HTTP and the WebSocket of a server (LISTEN, PATH_ADDED / REMOVED), a client's writes, values and polling |
| `pxs-core::net` *(macOS, Linux)* | `pxs/core/net/server.h`, `client.h`, `discovery.h`, `loop.h` | the sockets, POSIX only (macOS, Linux): an event loop, the OSCQuery server and client, the mDNS announcement and discovery; with it, the `pxs-headless` program |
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
cmake -S . -B build                              # add -DPXS_CORE_BUILD_RTMIDI=ON for --mtc-out and --mtc-in
cmake --build build
./build/pxs-headless serve --name demo --run --start 10:00:00:00   # a tree with a timecode, on the network
./build/pxs-headless discover
./build/pxs-headless browse 127.0.0.1 <port> --listen /timecode --set /timecode/run 0
```

`tools/pxs_headless.cpp` is the example of how the modules go together. LTC needs a sound card, which pxs-core does not
open: an application gives `TimecodeRouter` its audio devices.

Options: `PXS_CORE_BUILD_NET` (default on, off on Windows), `PXS_CORE_BUILD_TESTS` (default on when top-level), `PXS_CORE_BUILD_FUZZERS` (clang), `PXS_CORE_INSTALL`,
`PXS_CORE_WARNINGS_AS_ERRORS`, `PXS_CORE_SANITIZE`. Warnings and sanitizers apply to pxs-core's own targets only, never to
a consumer.

## Versions

[Semantic versioning](https://semver.org). Consumers pin commits from `main`; package releases use tags. See
[RELEASING.md](RELEASING.md) and [CHANGELOG.md](CHANGELOG.md).

## License

**Dual-licensed**: the GNU Affero General Public License, version 3 (`LICENSE`), **or** a commercial licence from the
copyright holder under a separate agreement, for products and stores the AGPL does not fit (a closed-source app, the Apple
App Store…). See [LICENSING.md](LICENSING.md); contributions follow [CONTRIBUTING.md](CONTRIBUTING.md).
