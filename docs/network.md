# The network

`pxs-core::net` is the transport of an application without a toolkit: macOS, Linux and Windows. It is built by default
(`PXS_CORE_BUILD_NET`). What the bytes mean is decided by `pxs-core::oscquery` and `pxs-core::mdns`, which open no socket.

## One loop, one thread

Everything runs on a `net::Loop`: sockets, timers, and functions posted from other threads (`post`, or a `poster()` that
stays safe after the loop is gone). Callbacks run on the thread that runs the loop. `stop()` may be called from any thread or
from a signal handler.

## Serving a tree

```cpp
#include <pxs/core/net/server.h>
using namespace pxs::core;

tree::Tree tree;
tree.addAction("/show/go", "N", [](const ValueList &) { return true; });

net::Loop loop;
net::OscService service(loop, tree, "MyShow");
if (!service.start()) return 1; // OSC over UDP, OSCQuery over HTTP and WebSocket, announced over mDNS
loop.run();
```

`ServiceOptions` sets the ports (0: any free one; a taken one falls back to a free one), `localOnly` (loopback, nothing
announced), `announce` and `learnSenders` (a sender that wrote hears the feedback).

- Clients that `LISTEN` get each change. For a value that moves on its own, with no write to the tree, call
  `pollSubscriptions()` at the rate wanted.
- Added and removed nodes are told as `PATH_ADDED`, `PATH_REMOVED` and `PATH_CHANGED`.
- `addTarget` names where signals and feedback go besides the learned senders (a numeric address).

## Reading another application's

`net::OscQueryClient` opens a host and port, reads `HOST_INFO` and the tree (`ready`), follows what it is asked to
(`listen`, over the WebSocket, or polled if the server does not push) and writes over OSC (`write`). `failed` says why it
could not.

## Discovery

`net::Discovery` finds OSCQuery servers (`_oscjson._tcp`) and tells `found` and `lost`. `net::Announcer` announces services
and says goodbye when stopped; `OscService` has its own. Both share UDP 5353 with the system's mDNS responder.

## pxs-headless

`tools/pxs_headless.cpp` puts the client, the discovery and the timecode server of `apps/` behind one command line.

```sh
pxs-headless serve --name demo --run --rate 25 --start 10:00:00:00   # /timecode, /timecode/run, /start, /locate
pxs-headless discover --seconds 5 --json
pxs-headless get 127.0.0.1 <port> /timecode/run --json
pxs-headless set 127.0.0.1 <port> /timecode/run true
pxs-headless browse 127.0.0.1 <port> --listen /timecode --set /timecode/run 0
pxs-headless link 127.0.0.1 <port> 127.0.0.1 <port of another> /channel/1 /front/dimmer   # the first application drives the second
```

Use the HTTP port for `get`, `set`, `browse` and `link`. With `--json`, discover prints one event per line,
browse prints each leaf and subsequent updates, and get prints one node. Exit code 2 signals
a usage error and 1 a failed request or invalid value. A successful set sends a UDP packet.
Read the value back with get if you need to verify the result.

`serve` also takes `--artnet-in PORT` (6454): it follows Art-Net's timecode. Built with `-DPXS_CORE_BUILD_RTMIDI=ON`, it takes `--mtc-out PORT` and `--mtc-in PORT`.

## Limits

- `net::UdpSocket` is IPv4 and IPv6, on one port, and so is the OSC of the server. The client, mDNS and DMX are IPv4. TCP accepts IPv4 and IPv6, IPv4 alone with `localOnly`.
- There is no TLS and no authentication: an OSCQuery server is for a network you trust. Use `localOnly` otherwise.
- The system's firewall may ask before a first connection or announcement.

## Ownership and shutdown

Keep the loop and tree alive until their service has stopped. Serialize tree edits,
observer registration and service teardown on the loop thread. For other threads,
capture a poster on the owner thread and post a command with copied arguments.
Prepare a binding's queued write on the owner thread before handing it off.
Workers must not race service teardown with direct calls into the tree.

A poster holds a weak reference to the queue. Closing the loop drops pending
tasks and rejects later posts. A task's captured objects can be destroyed on
the posting thread if it loses the race with shutdown. Do not capture objects
whose destructors require a specific thread without arranging their disposal.
Stop the loop and join its runner before destroying it.

Each service start creates a fresh lifetime token. A callback still in a tree
snapshot or queued for an earlier run checks that token before accessing the
service. This covers removal by an earlier observer during the same delivery.

## Queue pressure

`Loop(capacity)` accepts up to 4096 pending commands by default. `post()`
and the callable returned by `poster()` return false on rejection. The newest
command is rejected, preserving FIFO order among accepted commands. Check the
result for actions that must not be lost. `dropped()` counts rejections on the
live queue. One batch may already be executing while producers fill the next.
This limit counts commands, not the size of their captures.

## Interoperability and endurance

With tests enabled, set `PXS_LIBOSSIA_SDK` to the extracted ossia-cpp Linux
SDK root (see the pinned CI job). Run on an isolated test host with ports
38761 and 38762 available. The optional test creates an actual libossia
server and mirror. Run `ctest --test-dir build -R ossia_interop -V`.
The SDK is not linked into any production target.

Build the `tree_endurance` target and run `build/test/tree_endurance 86400`
for 24 hours. Each loopback cycle opens a new session, adds a node, checks
50 ordered UDP writes, removes the node, then closes both endpoints.
Check for a final PASS line and exit code zero. Intermediate counts alone
do not indicate completion.

## Starting an App project without a UI

Build from the pxs-core checkout with CMake and a C++20 compiler. The network module is enabled by default.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target pxs-headless pxs-example-lights
./build/pxs-headless project examples/lights.json --local --name Lights
```

The first JSON line reports the HTTP and OSC ports. Use the HTTP port with
`pxs-headless get 127.0.0.1 PORT /mix/level --json`. Use `--seconds 3` for a bounded run.
Omitting `--local` enables network access and announcement. The file is read before opening sockets.

`app::App::fromProject` constructs a fresh tree for scalar App version 2 projects. Each captured
value must have exactly one argument, a number, boolean or string. Numeric arguments become continuous
numbers. Newly saved projects also record numeric ranges. For legacy files without ranges the loader
uses the float range. The existing App loader restores presets and animations. No file is rewritten.

An application with native actions, device transports, custom types or its own document format needs
its own entry point. Register the same model, host callbacks and outputs in core for both front ends,
then call `app.open(path)` before `app.run()`. For example, `./build/pxs-example-lights examples/lights.json`
registers the flash action. A generic JSON file cannot reconstruct that callback. The generic runner
does not instantiate hardware outputs or execute arbitrary application code.

For a DMX host, call `device::DmxState::configure(registry, outputEndpointIds)` on patch changes.
The state owns its snapshot. Batch `send` calls, then consume `render()` before the next render or
reconfiguration. A removed address loses its value. A moved patch retains it. Use `clearLevels()`
when replacing the entire project. The transport is supplied by the host.
