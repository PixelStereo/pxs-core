# The address space

`pxs-core::tree` and `pxs-core::value`: what an application exposes, whatever shows or drives it. OSC, OSCQuery, presets,
animations and interactions are all views of this one tree.

## Values

`Value` is a closed set of types (bool, integers, floats, string, vectors, blob), and a node holds a list of them, one per OSC
argument. The mapping to OSC type tags and to JSON is here; the mapping to a toolkit's types is the toolkit's.

## Nodes

A node has an address, and may hold other nodes, a value, or both. Three kinds of leaves:

| Kind | State | Made with |
|---|---|---|
| parameter | a value, read and written | `add` |
| action | none: it is done when received | `addAction` |
| signal | none: the application emits it | `addSignal` |

A parameter is either bound by hand (`type`, `access`, `get`, `set` on the node) or declared with a `Parameter`
(`parameter.h`), which gives its label, type, range, step, unit and choices once and lets the tree serve them. Bound by hand:

```cpp
tree::Node &gain = tree.add("/mix/gain");
gain.type = "f";
gain.access = 3;
gain.get = [&] { return ValueList{Value(mix.gain)}; };
gain.set = [&](const ValueList &v) {
    const auto n = v.empty() ? std::nullopt : v[0].number();
    if (!n) return false; // refused
    mix.gain = static_cast<float>(*n);
    return true;
};
```

The application says when a value changed on its side (`changed`), and gives the tree an output for OSC feedback
(`setOutput`). A locked node refuses every write from outside.

## Presets and remote trees

A preset (`preset.h`) holds parameter values by address and the actions to run on recall. `oscquery::RemoteTree` (`oscquery/remote.h`) is the
tree of another application, read from its OSCQuery JSON.

## Choices that hold

- **No I/O.** The tree and what a server says about it are functions of the tree and bytes; sockets are elsewhere
  ([network.md](network.md)).
- **No toolkit façade.** Applications use `pxs::core::tree` directly; a toolkit layer only converts types.

## Selecting a C++20 target

| CMake target | Headers | Use |
|---|---|---|
| `pxs-core::tree_model` | `tree/model.h`, `tree/bind.h` | Local address space and object bindings. Links only to value. |
| `pxs-core::tree_osc` | `tree/osc_bridge.h` | Pattern dispatch, OSC feedback, the OSC and address-space vocabularies of a value. |
| `pxs-core::show_control` | `tree/parameter.h`, `tree/preset.h` | Parameter policy, capture and playback with timeline. |
| `pxs-core::tree` | | Every target above, for applications using the whole model. |
| `pxs-core::oscquery` | `oscquery/description.h`, `answer.h`, `remote.h`, `server.h`, `client.h` | What a tree says of itself as OSCQuery JSON, what a server answers, a remote device read as a tree. |

The targets work with both `add_subdirectory` and `find_package(pxs-core REQUIRED)`. Link the CMake targets instead of
a hardcoded archive list. The C interface uses a C header. Sockets and scheduling stay outside the model.

Use `write(path, args)` for a single local address. Pattern operations (`match`, both `apply` overloads), `message` and
`setOutput` require tree_osc. Adding a Parameter requires show_control. Local writes check access and locks.
`apply` counts both Changed and Unchanged as accepted. A handwritten boolean setter returning true counts as Changed. A bound property compares the value read back from its getter with the previous value.
An accepted change notifies value observers once with the effective value. A setter returning false must leave the object
untouched. Use `changed` after an application-side edit that bypasses the setter.

## Declaring a subtree

```cpp
#include <pxs/core/tree/bind.h>
namespace tree = pxs::core::tree;

struct Effect {
    float wet = 0.5f;
    static void describe(auto &b)
    {
        auto &mix = b.field("mix", &Effect::wet).range(0, 1).byDefault(0.5f);
        mix.label = "Wet mix";
        mix.animate = true;
        b.signal("peak", "f");
    }
};

void example()
{
    tree::Tree t;
    Effect effect;
    auto registration = tree::bind(t, "/layers/42/fx/7", effect);
    if (!registration) return; // registration.error() gives the conflicting path
    auto queued = registration.queuedWrite("mix", {0.25f});
    queued(); // execute on the application thread
    t.fire("/layers/42/fx/7/peak", {0.9f});
} // registration removes the subtree before effect dies
```

Choose persistent IDs for movable instances. Object addresses must remain stable until their move-only registration is
reset or destroyed. The owner keeps one registration per instance. Removing the subtree or clearing the tree invalidates
the registration. A queued write captured before removal is rejected even if a replacement now occupies the same path.

Use `b.child("transport", &Layer::transport)` to nest descriptors, `b.template base<Base>()` to compose at the same
level, and `b.action("go", &Layer::go)` for a method taking a const ValueList reference and returning bool.
`b.property(name, getter, setter)` accepts a getter on the object and a setter taking the object and typed value,
returning whether it accepted the write. Fields support bool, int, float, double, std::string and Vec2. Numeric ranges clamp
before the setter. Defaults describe reset values and do not initialize the object. Set `capture = false` for telemetry.

A 2D position uses one address with two OSC floats in x, y order.

```cpp
struct Cursor {
    float angle{};
    pxs::core::Vec2 position{};
    static void describe(pxs::core::tree::Builder<Cursor> &b)
    {
        b.field("angle", &Cursor::angle);
        b.field("position", &Cursor::position).byDefault(pxs::core::Vec2{0, 0});
    }
};

Cursor cursor;
auto registration = pxs::core::tree::bind(t, "/cursor", cursor);
t.write("/cursor/angle", {90.f});
t.write("/cursor/position", {pxs::core::Vec2{640.f, -120.f}});
```

Both `field` and `property` expose `Vec2` as `ff`. The bound setter receives both coordinates together.
A local write or OSCQuery client write accepts a single Vec2 or two floats. Values keep their native scale.
For different axes, use `.domains({{0, 1920, "px"}, {0, 1080, "px"}})` on the field or Parameter.
Provide one domain per component. Vec3 and Vec4 use the same convention with `fff` and `ffff`.
An optional `range(low, high)` clamps each axis independently to the same bounds. The unit applies to both axes.

For runtime declarations use `Declaration d("/fx/7")`, fill entries from `d.add("/fx/7/mix", Kind::Parameter, "f")`
(including get and optionally set), then call `std::move(d).mount(t)`. The builder and runtime descriptors use the same
validation. Mount roots must be new, absolute and nonempty. Duplicate addresses and characters that would require OSC
name normalization fail before publishing any node. The prototype is C++ only. C clients can continue using the existing
C API. Preset paths remain absolute.

## Structure and publication

`addStructureObserver` returns an id for `removeStructureObserver`. Retain each id and remove it when its consumer stops.
Callbacks run synchronously on the application thread in registration order.
The listener snapshot is fixed per event. Subscribing or unsubscribing during dispatch affects subsequent events.
Callbacks may query the tree. Defer topology edits and destruction until the current callback or write returns.
Callbacks must not throw. Serialize access on the owner thread.

```cpp
{
    auto update = t.beginUpdate();
    t.remove("/effects");
    t.addSignal("/effects/peak", "f");
    t.addAction("/effects/reset", "N", [](const auto &) { return true; });
}
```

The outermost guard publishes on scope exit, including early return. Mutations are visible locally immediately and
there is no rollback. Value notifications are independent. Events describe final subtrees in lexicographic path order.

- Added reports the highest new path. Removed reports a path after removal. Adding then removing a new path cancels it.
- Replacing an existing path produces Updated. OSCQuery sends PATH_CHANGED so clients can fetch the subtree again.
  After direct metadata edits call `metadataChanged(path)`. A rename uses removal and addition at distinct paths.
- Clearing supersedes the whole batch. A single Cleared at / tells clients to reread the final tree, including any rebuild.
- Outside a group, plain `add` immediately announces creation. Use a group when filling a node by hand. Helpers for
  parameters, actions, signals and mounts group their initialization automatically.

### Dispatch across threads

Create the tree and prepare each queued write on its owner thread. The destination must already exist and
be writable. A producer can pass the callable to a copy of `net::Loop::poster()` captured on that thread.
The owner loop runs it and checks the current lock. With Qt, use a queued invocation on the owner object.
Do not read the tree from the producer. Publish copied values or immutable snapshots to other threads.
A queued write expires when its mount or its target disappears, including replacement of a nested mount.
For manual callbacks, remove and recreate the node when switching owners. Assigning a new function to
`node.set` directly does not change the node's identity.

## Allocation and lifetime notes

Notification takes a shared snapshot of subscriber handles. It copies the
registry only when a subscription changes during delivery. Mutable callbacks
keep their identity across these changes. A callback can still be invoked
for the current event after unsubscription. Guard a destructible receiver
with a weak lifetime token or defer its destruction.

Registration, paths, value snapshots and the pending map of a grouped edit
can allocate. This API is unsuitable for a hard real-time callback. Use the
change feed for that boundary. Keep the tree alive through the end of an
update scope, and unbind borrowed objects before destroying them.

## Delivery and restoration

Construct and use a tree on its owner thread. In every build, a lookup, write,
structural edit or subscription change from another thread stops the program with
a message, rather than racing silently. Use `onThread()` to check affinity and
`Loop::poster()` for work from another thread. Synchronize
shutdown with producers. A node pointer remains borrowed.

A valued signal remembers the last delivery through either `fire` or
`fireIfChanged`. Replacing the binding clears that history. Nil impulses
always fire. A setter may report its own change via `changed`. The enclosing
write or reset then skips its fallback notification.

`setLockedPaths` replaces both current and pending locks. An empty list clears
both. Only actual transitions notify observers, after all locks are restored.
An invalid scalar default rejects the entire declaration at mount time.
`STEP_SIZE` communicates a numeric UI increment and does not quantize writes.

To measure literal dispatch, configure Release with tests enabled, build the
`tree_dispatch_bench` target and run `build/test/tree_dispatch_bench`. Each row
uses 100,000 calls to the same action. The counter covers ordinary scalar
C++ allocations during the timed loop. It excludes setup and wire decoding.
