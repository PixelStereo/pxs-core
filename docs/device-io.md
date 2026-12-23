# Devices, endpoints and patches

`pxs-core::device`: what an application drives or reads, where it is connected, and in which direction. A MIDI port or an OSC socket
both sends and receives, so the direction belongs to the patch, not to the endpoint.

## Model

- **Endpoint** (a point of the transport): `id`, `kind`, `name`, `manual`, and per kind its identity:
  - `osc`: `host`, `port`
  - `oscquery`: `host`, `port` (its HTTP port), or its name when found on the network
  - `midi`: `midiPort` (the port's name, empty for the first one). One port, both directions. `midiPort` = `@virtual`
    (`kVirtualMidiPort`): the application's own ports, made by the platform for others to see, an input and an output named after the
    endpoint (`virtualPortName`: `Show Midi In`, `Show Midi Out` for the endpoint `Show Midi`). Its key is `midi:@virtual:<name>`.
  - `audio`: `audioDevice` (an audio device's name, `@default` for the system's)
  - `dmx`: a DMX output; its settings are the application's, under the same id.
  No direction.
- **Device** (what is driven or read): `kind` (`oscquery`, `osc`, `dmx`, `midi`, `timecode`), `name`, `addresses`, `patches`.
  A `timecode` device has no addresses: it is a time source, not a set of parameters.
- **Patch**: `endpoint`, `direction` (`in` or `out`), and where it sits on the endpoint:
  - `dmx`: `universe`, `start`
  - `audio`: `channel` (1 is the first channel of the audio device)
  - `osc`, `midi`, `oscquery`, `timecode` on `midi` or `dmx`: none

## What may be patched together

`bool allowed(Kind device, Kind endpoint, Direction direction)`:

| device    | endpoint   | direction   | meaning                                   |
|-----------|------------|-------------|-------------------------------------------|
| oscquery  | oscquery   | out         | values sent to the server                 |
| osc       | osc        | out, in     | values sent, or received  |
| dmx       | dmx        | out         | the universes the output sends            |
| dmx       | dmx        | in          | Art-Net / sACN receive        |
| midi      | midi       | out, in     | notes and controls sent, or received      |
| timecode  | midi       | out, in     | MTC sent, or read                         |
| timecode  | audio      | out, in     | LTC sent, or decoded                      |
| timecode  | dmx        | in          | Art-Net timecode (ArtTimeCode) read       |

`Registry::patchProblem(device)` reads this table. `validate()`, the Devices UI and the combo boxes read it too. Nothing else decides what can
be patched.

## What the application does

- Opens what is patched (sockets, MIDI ports, audio devices) and shows it. A patch whose receiver it has not written stays offline, and says so.
- Keeps what is its own about a device (its settings of a DMX output, its video outputs of ATC) under the same id.

## Patching and routing

Two decisions about a device that were each application's are made here, over a `Store` (`device/store.h`) that the platform implements:

- **Patching** (`device/patching.h`). Nobody makes or removes an endpoint by hand: `connect` and `relink` take the endpoint a connection needs (the one
  with the same key, or a new one) and `disconnect`, `removeDevice` and `relink` let go of one nothing uses any more (audio endpoints stay: they are
  rows of their own). A refused connection leaves no endpoint behind. Several devices may share an endpoint; `moveAll` moves them together.
- **Routing** (`device/routing.h`). `route(directory, mute, device, direction)` gives the endpoints a value goes to: every patch of the device in that
  direction on an endpoint that is there. Muting a kind stops that kind (a device of it, or an endpoint of it); `Refusal` says why a value goes
  nowhere. `SoundingNotes` keeps the MIDI notes started and not ended, so that a muted or lost port can be told to end them.

- **Inputs** (`device/inputs.h`). `Inputs` says what a received message is for: `receiveOsc` (by UDP port), `receiveMidi` (by endpoint; it joins the
  halves of a fine control change), `receiveDmx` (by universe). `received` gives the device, the path and the value in native units; `value` the last one.

What is opened (sockets, MIDI ports, audio) and what is shown stay the platform's.
