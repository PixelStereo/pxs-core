# Design

## What belongs in pxs-core

What decides what the bytes or the nodes **mean** is here, once, for every application: codecs, the address space, OSCQuery,
timecode, devices, animations, interactions. What only **shows** them (widgets) or belongs to a toolkit (signals, `QString`)
is in the layer above.

Three layers, from the inside out:

1. **Pure logic.** A function of its input, or an object with state and no I/O: every codec, the tree, the OSCQuery server and
   client sessions, mDNS packets. It takes bytes and gives bytes. This is what a toolkit with its own transport links.
2. **Threads and timers, no hardware.** `TcClock` and `TimecodeRouter` are shared between threads; the router runs its own and
   opens MIDI ports and audio devices only through factories the application gives.
3. **The platform.** `pxs-core::net` (sockets, interfaces, discovery), the optional `pxs-core::rtmidi` (MIDI ports) and the
   optional `pxs-core::audio` (sound cards). Platform calls stay in these, apart from the millisecond timer the router asks
   Windows for.

No module uses Qt. Only `pxs-core::audio` opens a sound card, and no other module links it: the router sends LTC through the
audio device the application gives. The sound cards are here, apart from the video transports of pxs-av, so that an
application takes them without the rest, and `miniaudio` exists once.

## The rule of every application: it is complete without a face

A Pixel Stereo application is its core. Everything it **does** (its parameters, animations, interactions, presets, project file, devices, its
clock, and its network: OSC, OSCQuery, mDNS) lives in pxs-core and runs with no window, no toolkit and no display: `pxs-core::app` is that
application, and `pxs-headless` is one. The interface (Qt, Flutter, a web page, nothing) is a **face** put on it:

1. **The face only shows and edits.** It reads and writes through the tree and the handles of the application. It owns no state the
   application needs to run, so removing it removes nothing but the pictures.
2. **The network and the clock are the core's.** An application has one network stack, `pxs-core::net`, and one cadence, decided by the
   core (`app::Options::frameRate`). A toolkit lends the core only what it must: a wait on the sockets and the time the core says
   (`App::waitingOn`, `App::nextDueMs`, then `App::pump`) and its widgets. It does not run its own sockets, discovery or timers for what the core already does, and it never decides a rate.
3. **Anything an application does is reachable without its face**: over OSC and OSCQuery, from `pxs-headless`, from a test. A feature that
   only works through a widget is not finished.
4. **The proof is a test with no UI**: the application starts, answers OSCQuery, takes a write and animates, with no widget created. Every
   application has one before its face is written.

The three applications of `apps/` follow this rule and are what the tests of the assembled library run: bytes come in (OSC, OSCQuery, MIDI),
bytes go out (Art-Net, sACN, MTC, OSC), and nothing in between is made for the test. A pure module (a codec, a filter, the tree) keeps a test
that links it alone, which proves that it stands alone.

## Rules for every module

1. **Bounded by construction.** Every length read from input is compared against the room left (never `pos + n`); loops and
   allocations are bounded by the input size and a named limit; no recursion without a depth limit.
2. **All or nothing.** A decoder that fails leaves its output as it found it.
3. **No toolkit types.** Text is UTF-8 in `std::string`; a character is a Unicode code point (never a UTF-16 unit); a byte that
   is not valid UTF-8 is kept, and stays distinct from every other.
4. **One extra copy is a bug on a hot path.** Decoders take `(const uint8_t *, size_t)`; the `Bytes` overloads are conveniences
   over them. Encoders can append to a caller's buffer.
5. **The wire format is the contract.** Golden vectors are generated from a reference implementation and not edited to make a
   test pass.
6. **The network is hostile.** Connections, subscriptions, learned destinations and mDNS records all have a limit.

## One implementation, adapters around it

pxs-qt keeps its public API and implements it on pxs-core, converting at the boundary: a bug fixed here is fixed everywhere,
and pxs-qt's tests run through the adapters, so they guard the conversion.
