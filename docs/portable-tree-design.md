# Making the parameter tree portable — design proposal (stage 2 and after)

Status: **proposal, for review**. Nothing here is implemented. Stage 1 (MIDI messages, the change feed) is in pxs-core 0.3.0.

## Goal

A tool that has no Qt — a command-line gateway, the Flutter mobile apps through a C ABI, a server — must be able to declare
an address space (parameters, actions, signals), be driven by OSC, be described to OSCQuery clients, save and recall
presets, and tell its listeners what changed: with the **same behaviour** as the Qt applications, from **one**
implementation. The Qt applications keep working, and Qt stays the layer that adds sockets, signals and widgets.

## What is in the way (measured on pxs-qt 18f71e0)

| Module | Lines | Qt types in its interface |
|---|---|---|
| `params/Parameter` | 371 | `QString`, `QVariant` (value, default, bindings), `QJsonValue`, `QStringList`, `QList<int>` |
| `tree/Tree`, `Node` | 632 | `QString`, `QVariantList`, `QJsonArray/Object`, `osc::Message`; **public data members** (`type`, `access`, `range`, `get`, `set`, …) that applications assign |
| `tree/Preset` | 170 | `QJsonObject` |
| `oscquery/*` | 800 + 323 (mDNS) | QtNetwork sockets, `QJsonObject`, `QObject` |
| `ChangeFeed` | 56 | `QString` (a portable one exists since 0.3.0) |

Applications are the constraint, but only one of them really: measured on the seven repositories, NyxMap has 431 mentions of
`Parameter`/`ParamInfo` in 36 files and 166 assignments to `Node` members; Kadran has 16 and 32; AtemRemoteOSC 5 assignments;
MpOsc, ISFLab and Cold-Flame next to nothing; DMXPulse none.

## Design

### 1. A portable value
`pxs::core::Value`, a closed variant (the lesson of libossia: a fixed set beats a dynamic one):

`Impulse | bool | int32 | float | double | string | Vec2 | Vec3 | Vec4 | Blob | List`

`Vec2/3/4` are `std::array<float, N>` (a colour is a `Vec4` with an extended type `color.rgba`, as OSCQuery says it). A node
holds `std::vector<Value>`, one per OSC argument, exactly what `QVariantList` is today. The OSC mapping is fixed and
tested: `Vec3` is `fff`, `TYPE "fff"`, `RANGE` per component. Conversion to and from `osc::Value` (pxs-core 0.2) and to
JSON is in pxs-core; conversion to and from `QVariant` is in pxs-qt, with a round-trip test over every case the Qt tree
handles today.

### 2. A portable Parameter and Tree
`pxs::core::Parameter` and `pxs::core::tree::{Node, Tree}` with the semantics of today's classes, in `std::string` and
`Value`, **no Qt, no global state**, thread rules written in the header. `ParamInfo` keeps its fields (type, ramp, access,
range, limits, step, choices, unit, extended type, …). JSON (OSCQuery answers, presets, project files) uses
**nlohmann/json**, vendored as one pinned header with its licence in `LICENSES/` (REUSE-checked).

### 3. The Qt layer is an adapter, and the behaviour is the contract
pxs-qt keeps `pxs::Tree`, `Node`, `Parameter` and their signatures. The regression gate is what exists today: `tree_test`,
`params_test`, `preset_test`, `oscquery_spec_test`, `server_test`, plus a **differential test** of the old Qt tree against the
adapter over randomly generated trees and OSC traffic (what `apply` does, what `json()` returns, what a preset saves),
exactly as was done for the codecs. The Qt `ChangeFeed` moves onto `pxs::core::ChangeFeed` here, where the conversion
cost disappears (the tree notifies in `std::string`).

### 4. OSCQuery is sans-I/O
The core builds the answers (`FULL_PATH`, `CONTENTS`, attributes, `HOST_INFO`) and parses the requests (`?VALUE`, `LISTEN`,
`PATH_ADDED`…) as functions of the tree and bytes. An HTTP/1.1 request parser and WebSocket upgrade are state machines
over bytes (the framing and the handshake key exist since 0.2); mDNS is a packet builder and parser. **The protocols open
no socket**: Qt uses QtNetwork, Flutter uses `dart:io`, and a program without a toolkit uses `pxs-core::net`. The same golden vectors and
fuzzers apply to every new parser (an HTTP parser is new attack surface).

### 5. A C ABI for Flutter
`pxs-c`: opaque handles, flat structs, no exception crossing the boundary, an event queue to poll (no callback from a
foreign thread into Dart), ownership written per function. Generated Dart bindings with `ffigen`. Versioned separately:
it is the hardest surface to change once published. Only codecs, values, tree and OSCQuery pure parts are exposed.

## The one hard problem: `Node`'s public data members — decided: B
Applications assign `node.type`, `node.get`, `node.set`, `node.range`… With a portable core those become accessors, so
the API changes. Options that were weighed: **A** a source-compatible shim (a Qt tree that mirrors a core tree: two
structures to keep in step, for a transition), **B** a clean break, **C** two trees (rejected: the duplication the split was
meant to end). **B is retained**, in a form that costs less than it sounds:

- **No lockstep release.** Applications pin pxs-qt by commit. The break lands on pxs-qt `main` without touching any
  application; each one moves to the new pxs-qt when its own PR is ready and green. NyxMap, the one with the real work and a
  rework planned anyway, moves last.
- **No Qt façade either.** The end state is that applications use `pxs::core::tree` and `pxs::core::Value` directly, and
  pxs-qt keeps only what is Qt: converters (`QVariant` ⇄ `Value`, `QJsonValue` ⇄ `json`), signals, widgets, QtNetwork transport.
  Less Qt code to maintain than a façade would be.
- **Same first steps as A.** The portable `Value`, `Parameter` and `Tree`, tested against the current Qt tree by the
  differential harness, are needed whichever option is chosen; only the last step differs.

## Order of work
1. Value + conversions + golden vectors (pxs-core 0.4).
2. Parameter and Tree in core, with the differential harness against the Qt tree (0.5); Qt adapter, shim (A).
3. Presets and JSON (nlohmann) (0.6).
4. OSCQuery pure parts, HTTP parser, mDNS packets (0.7), each with a fuzzer.
5. pxs-qt drops its own `Tree`/`Parameter` for converters over the core ones (the break, on `main`, no application affected).
6. Each application moves to it in its own PR, smallest first (DMXPulse, Cold-Flame, MpOsc, ISFLab, AtemRemoteOSC, Kadran),
   NyxMap last, as part of its rework; then `pxs-c` and the Flutter binding.

Each step is a pxs-core tag and a pxs-qt PR; none leaves a repository in a state its CI cannot judge.

## Decisions needed
1. ~~A, B or C~~ — B, see above (the maintainer's proposal; to confirm on this PR).
2. **Value set**: is `Vec2/Vec3/Vec4/Blob/List` right, or is anything missing (a `Color` of its own? integer vectors?).
3. ~~Mobile networking~~ — the core does its own networking (`pxs-core::net`); Qt and Flutter keep their transports.
