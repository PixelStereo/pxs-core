# Putting pxs::ui in the applications

A proposal, to be agreed before the adapters are written: who owns a value, how a control of `core::controls` becomes a widget, and
how Flutter paints. What the code does today is said as such; the rest is not written yet.

## What exists

- `ui::Surface::remove`.
- The Qt host: `pxs::coreui` in pxs-qt (`SurfaceWidget`, `ControlWidget<T>`, `KnobWidget`).
- The C interface, `pxs_ui_*` in `pxs/c/pxs.h`, marked provisional; Dart `PxsUi` in `dart/`; Flutter `PxsUiController` and `PxsUiView` in
  pxs-flutter. It compares each control's drawing to know which changed.
- Not done: the measure on a phone that section 3 asks for before the C interface is fixed, the value contract and its driver,
  `ui_controls`, accessibility.

## Dependencies

```
core::controls ──┐
                 ├── ui_controls ──┬── c ── Dart FFI ── pxs-flutter ── OSCQontrol
ui ──────────────┘                 └── pxs-qt (C++, no C interface)
```

`ui` depends on `timeline` only, and never on `core::controls`: a Qt application uses a knob without a control, its JSON or OSC.
`ui_controls` depends on both, and nothing below it depends on it. `test/module_graph.cmake` checks the first rule today, and
will check the second.

## 1. Who owns a value

**The application's model does.** A widget holds what it shows, and what the hand wants while it holds it.

```
gesture -> widget -> intent -> model (physics, filters, routing) -> effective value -> widget -> drawing
```

| Moment | Widget | Model |
|---|---|---|
| Begin | takes the hand's value from what is shown | marks the numbers held; keeps their values for a cancel |
| Update | says the intent, and which numbers it is about | runs physics and filters, sends, gives back the effective value |
| End | lets go | commits (one undo step); physics takes over |
| Cancel | says so | puts back what it kept, or what came from outside since |
| Outside value, not held | shows it | is its source |
| Outside value, held | shows the hand's value; with physics, the effective one | keeps it for a cancel; the hand wins |

A widget without a model (a Qt dialog) keeps today's behaviour: it holds the value and `cancel()` restores it.

**What differs today**, and is the work of phase 1:

- One value serves as both the hand's and the effective one. A bound `Number::edit` compares the intent with what `get()` returns:
  with physics, the two differ, and an intent equal to the effective value is dropped.
- `cancel()` restores the value from before the gesture, over a newer one from outside. Only `PointsPad` keeps the newer one, for a
  ball set from outside.
- A held number takes an outside value at once, and the next move of the hand writes over it.
- `onEdit` says that something changed, not which number (spread or value, x or y, which bar, which handle).
- OSCQontrol's engine has no cancel. A cancel cannot take back what a filter or a delay already sent: it sends the old value.
- The physics and the filters are pxs-core's, but what drives them is written twice (below).

### One driver for physics and filters, in C++

The computing is already shared: OSCQontrol calls `physics::step` and the filters' processor over the C interface. What drives them is
not: when to step, which numbers the hand holds, what to keep, what to send. The filters have `controls::FilterRunner` in C++, not
exposed in the C interface, and a twin of it in Dart. The physics is driven inside `Hub`, and again in OSCQontrol's `Engine`.

This driver is the table above, so it is written once, in `pxs-core::controls`:

- one class takes begin, update (with the numbers it is about), end, cancel, an outside value and a time step, and gives back the
  effective values and what to send, after physics and filters;
- it starts from `FilterRunner` and from the physics now inside `Hub`, which then uses it;
- it is exposed in the C interface, and OSCQontrol's `FilterRunner` and the body handling of its `Engine` are removed;
- routing values to devices, and the clock, stay the application's.

`Surface` also needs, before the C interface is fixed: one way to type a text (`Surface` calls `onType`, so `Request::Text` is never sent, and no key opens a text field).

## 2. From a control to a widget (`ui_controls`)

- It builds a widget from a `core::controls::Control` (`kind` and `widget`), and applies a new definition to it without ending a
  gesture that still makes sense.
- **JSON is for definitions only.** Values cross as doubles, in the order of `Control::numbers()`; a text crosses as text (its
  `numbers()` are a hash).
- The widget keys and their defaults, now in OSCQontrol (`Control.widgetName`, `tile.dart`), move here:

| kind | widget keys (default first) |
|---|---|
| slider | slim, vslim, fader, vfader, knob, number, meter, hmeter, readout, graph |
| toggle | switch, led |
| choice | buttons, menu, readout |
| button | hold, tap (led when it only shows a signal) |
| color, pad, points, adsr | one each |
| multi | multi, hmulti |
| text | field, readout |
| group | a section header |

- `defaultSize`, `phoneSize` and `minSize` move with them, so that both frontends lay a page out alike.
- A signal is read only.
- Missing for it: a name on each ball of `PointsPad`, and each control's description for accessibility (role, name, value text,
  actions). The tile header (name, value, reset, SIGNAL) is drawn here, not in `ui`.

## 3. Painting in Flutter

### Measured

100 controls (knobs, sliders, faders, switches, meters, full graphs, pads of 4 balls, curves), painted into a `DrawList` in C++,
`-O2`, Apple M4 Max, mean of 500 frames:

| | |
|---|---|
| C++ paint | 0.07 ms a frame |
| commands | 1 614 (209 with a gradient) |
| path points | 5 568 |
| text | 321 bytes |

So the widgets' own drawing is not the cost. **Not measured**: a phone's processor, the copy into flat buffers, the replay in Dart
and the rasterising. Those decide, and are what the prototype is for.

### Design to prototype

- One `Surface` for a page or a visible group.
- One FFI call a frame returns the draw lists of the controls **that changed**, each with its control: Dart keeps a `ui.Picture` for
  each control and records only those again. (Not a clipped layer for each: glows and shadows leave a control's bounds.)
- Flat arrays of plain structs (commands, points, gradient stops, UTF-8 text), owned by the surface, grown and reused, valid until
  its next paint. Dart reads them in place and keeps no pointer to them.
- Edits, haptics and requests are queued, and read after each call; no callback for each value.
- No JSON during a gesture or an animation.
- Each control says when it is dirty. Today nothing does, and `Meter` and `Graph` are always `animating()`.
- One font, bundled by each host, and the same rules for elision and for a value that is never cut. Same look within a tolerance,
  not the same pixels as cairo.

### The prototype passes when

Proposed limits, to agree on: on a mid-range Android phone and an iPhone, in profile mode, 100 controls of which 10 move and 2 are
held: build and raster each under 8 ms at the 95th percentile, and no memory growth over 10 minutes. If it does not: first a shadow
command in the draw list (a shadow is now 4 to 6 translucent fills), then coarser invalidation. The C interface is fixed after this.

## Android, apart from the widgets

pxs-flutter declares no Android platform and builds no `libpxs_c.so` for it, OSCQontrol's Android project builds none either, and
OSCQontrol calls `Pxs.open()`, unguarded, before `runApp`. Expected: the call throws and the application never draws on Android.
Not confirmed on a device or from an APK. The fix belongs to pxs-flutter (an `android` platform with `ffiPlugin` and a CMake build like `linux/`), with a CI
step that checks the APK holds the library and, better, starts it.

## Order

1. `Surface`, the value contract and its driver (used by `Hub`), cancel and dirtiness; the C++ gallery; merge.
2. `ui_controls`, and a gallery fed from real controls.
3. Qt: knob, slider, switch, pad of balls.
4. The C interface (the driver included) and Flutter on the same four, then the measures above.
5. The other widgets, accessibility, theme.
6. OSCQontrol and pxs-qt, one widget at a time, each old one removed once its replacement is validated.
