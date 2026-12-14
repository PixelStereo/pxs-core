# Which repository do I use?

There are three, one per kind of application. They share one core, so a rule (what a leaf is, what a parameter must say, how a reset works) is written once.

| Repository | For | What it has | Language |
|---|---|---|---|
| **pxs-core** | the rules, for everyone | the address space (parameters, actions, signals, the tree), the OSC codec, all of OSCQuery (the JSON, the HTTP and WebSocket sessions of a server and a client, mDNS), timecode (LTC, MTC, clock, router), presets, MIDI and DMX frames, the change feed. No UI, no Qt. Its own networking in `pxs-core::net` (sockets, discovery; macOS, Linux, Windows), so that an application runs on pxs-core alone. A C interface (`pxs.h`) for other languages, and the Dart bindings of it (`dart/`, generated from the C header). | C++20, C, Dart bindings |
| **pxs-qt** | an application written with Qt (NyxMap, Kadran desktop, MpOsc…) | the Qt face of the core (`Parameter`, `ChangeFeed`, `pxs::convert`: QString, QVariant, QJson at the edge), Qt's sockets, MIDI ports and audio devices around the core's protocols (OSC over UDP, OSCQuery over HTTP and WebSocket, mDNS), the widgets | C++ / Qt |
| **pxs-flutter** | a Flutter application, on iOS and Android (OSCQontrol, OMTCam) | the native library built into the app, the Dart API over the C interface, and the sockets in Dart (`dart:io`: UDP, HTTP, WebSocket) and Bonjour | Dart / Flutter |

There is no separate "pxs-dart" or "pxs-mobile": the Dart bindings are the `dart/` folder of pxs-core (pure Dart, no Flutter, usable from a command line tool),
and what is specific to phones (packaging the native library, Bonjour, the sockets) is pxs-flutter. An application uses **one** of pxs-qt or pxs-flutter, never both.

The rule for what goes where: if it decides what the bytes or the nodes *mean*, it is in pxs-core, once. If it only moves them (a socket) or shows them (a widget),
it is in the layer of the application's toolkit. An application with no toolkit (a command-line tool, a service) takes the core's own sockets,
`pxs-core::net`.

Whatever the toolkit, the application stays **complete without it**: its logic, its state, its network and its clock are the core's, and the toolkit
is only a face on them (see "The rule of every application" in [design.md](design.md)). pxs-qt's own Qt sockets (OSC over UDP, OSCQuery over HTTP and
WebSocket, mDNS) are a transitional second stack, to be retired in favour of `pxs-core::net` driven by Qt's loop (`pxs::App`).
