# Devices, endpoints and patches: IN and OUT

Status: plan for pxs-core 0.21.0. Direction moves from the endpoint to the patch. Timecode and audio join the model.

## Why

The Ports tab asked for an IN or an OUT endpoint before any device existed, and an endpoint could only be one direction. A MIDI port is one port
with an input and an output. An OSC socket can send and receive. The direction is a property of how a device is connected, so it belongs on the
patch.

## Model

- **Endpoint** (a point of the transport): `id`, `kind`, `name`, `manual`, and per kind its identity:
  - `osc`: `host`, `port`
  - `oscquery`: `host`, `port` (its HTTP port), or its name when found on the network
  - `midi`: `midiPort` (the port's name, empty for the first one). One port, both directions. `midiPort` = `@virtual`
    (`kVirtualMidiPort`): the application's own ports, made by the platform for others to see, an input and an output named after the
    endpoint (`virtualPortName`: `NyxMap Midi In`, `NyxMap Midi Out` for the endpoint `NyxMap Midi`). Its key is `midi:@virtual:<name>`.
  - `audio`: `audioDevice` (an audio device's name, `@default` for the system's)
  - `dmx`: a DMX output; its settings are the application's, under the same id.
  No direction.
- **Device** (what is driven or read): `kind` (`oscquery`, `osc`, `dmx`, `midi`, `timecode`), `name`, `addresses`, `patches`.
  A `timecode` device has no addresses: it is a time source, not a set of parameters.
- **Patch**: `endpoint`, `direction` (`in` or `out`), and where it sits on the endpoint:
  - `dmx`: `universe`, `start`
  - `audio`: `channel` (1 is the first channel of the audio device)
  - `osc`, `midi`, `oscquery`, `timecode` on `midi`: none

## Compatibility (one table, in pxs-core)

`bool allowed(Kind device, Kind endpoint, Direction direction)`:

| device    | endpoint   | direction   | meaning                                   |
|-----------|------------|-------------|-------------------------------------------|
| oscquery  | oscquery   | out         | values sent to the server                 |
| osc       | osc        | out, in     | values sent, or received (in: not wired)  |
| dmx       | dmx        | out         | the universes the output sends            |
| dmx       | dmx        | in          | Art-Net / sACN receive (not wired)        |
| midi      | midi       | out, in     | notes and controls sent, or received      |
| timecode  | midi       | out, in     | MTC sent, or read                         |
| timecode  | audio      | out, in     | LTC sent, or decoded                      |

`Registry::patchProblem(device)` reads this table. `validate()`, the Devices UI and the combo boxes read it too. Nothing else decides what can
be patched.

## Not in the core

- **ATC to viewports** is app-owned: NyxMap keeps its viewport routes, keyed by the timecode device's id. pxs-core knows nothing of viewports.
- **Receiving** (OSC in, DMX in, MIDI in, LTC decode, MTC read): the model accepts the patches. An endpoint whose receiver is not wired is
  offline, with its status saying so. Nothing shows as connected until a receiver exists.

## Breaking changes (pre-1.0, no compatibility kept, per AGENTS.md)

- `Endpoint` loses `direction`; `Patch` gains `direction` and `channel`.
- `Kind` gains `Timecode` and `Audio`. `Audio` is an endpoint kind only, `Timecode` a device kind only.
- Saved JSON: endpoints have no `direction`; patches have `direction` and `channel`; keys become `osc:127.0.0.1:9001`, `midi:<port>`, `audio:<device>`.
- `defaultEndpoint(kind, direction)` becomes `defaultEndpoint(kind)`.
- `Registry::endpoints()` sorts by kind then name.

## Phases

1. pxs-core 0.21.0: this model, JSON, registry, compatibility table, tests.
2. pxs-qt: Ports lists IN and OUT per kind; DMX outputs become DMX endpoints edited in Ports (the existing `dmxoutview` is reused); the
   TimecodeOutputs registry is folded into Devices (timecode devices, MIDI and audio endpoints, OUT patches).
3. NyxMap: fixtures move to application universe numbering (wire conversion at send time); FixturePatch.outputs goes; the DMX Outputs and
   Timecode tabs go; project format bumped.
4. OSCQlock: builds against the new pin.

## Patching and routing

Two decisions about a device that were each application's are made here, over a `Store` (`device/store.h`) that the platform implements:

- **Patching** (`device/patching.h`). Nobody makes or removes an endpoint by hand: `connect` and `relink` take the endpoint a connection needs (the one
  with the same key, or a new one) and `disconnect`, `removeDevice` and `relink` let go of one nothing uses any more (audio endpoints stay: they are
  rows of their own). A refused connection leaves no endpoint behind. Several devices may share an endpoint; `moveAll` moves them together.
- **Routing** (`device/routing.h`). `route(directory, mute, device, direction)` gives the endpoints a value goes to: every patch of the device in that
  direction on an endpoint that is there. Muting a kind stops that kind (a device of it, or an endpoint of it); `Refusal` says why a value goes
  nowhere. `SoundingNotes` keeps the MIDI notes started and not ended, so that a muted or lost port can be told to end them.

What is opened (sockets, MIDI ports, audio) and what is shown stay the platform's.
