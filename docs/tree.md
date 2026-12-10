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

A preset (`preset.h`) holds parameter values by address and the actions to run on recall. `RemoteTree` (`remote.h`) is the
tree of another application, read from its OSCQuery JSON.

## Choices that hold

- **No I/O.** The tree and what a server says about it are functions of the tree and bytes; sockets are elsewhere
  ([network.md](network.md)).
- **No toolkit façade.** Applications use `pxs::core::tree` directly; a toolkit layer only converts types.
