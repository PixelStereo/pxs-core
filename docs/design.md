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
