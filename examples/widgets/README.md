# pxs::ui and its gallery

`pxs-core::ui` holds widgets without a toolkit (`include/pxs/ui`): RangeKnob, Slider, XYPad.

## Build and run

Needs SDL3 and cairo (`brew install sdl3 cairo`). Only this demo depends on them.

```sh
cmake -S . -B build-ui -DPXS_CORE_BUILD_WIDGETS_DEMO=ON
cmake --build build-ui --target pxs_example_widgets
./build-ui/examples/widgets/pxs_example_widgets
./build-ui/examples/widgets/pxs_example_widgets --png gallery.png --scale 2 [--light] [--disabled]
```

## The boundary

| pxs::ui | The host |
|---|---|
| Value, range, skew, snaps, gestures, cancel | Events, translated to `press` / `move` / `release` / `key` |
| Geometry and the drawing, as a `DrawList` | The painter that replays it (`cairo_painter.cpp`) |
| Formatting and parsing a value (`textRect`, `commitText`) | Text entry, focus traversal, accessibility, menus |
| Which pointer to show (`cursor`) | Setting it |

A `Text` command never leaves its rect: the painter elides a label, and draws a value (`whole`) smaller.

A widget holds its value, or reads and writes it through `Number::binding`. `onEdit` brackets each gesture (`Begin`,
`Update`, `End` or `Cancel`), which is the application's undo step. Writes from outside (`setValue`) are never signalled.

## Cost

The gallery's page (9 widgets, 1520 x 1040 pixels) takes about 6 ms to draw with cairo on an Apple Silicon Mac, a knob
about 0.6 ms: the baseline to compare against.

## A new widget

1. Its tests in `test/ui_test.cpp`: input trace in, values and gestures out.
2. A `Control` in `include/pxs/ui/controls.h`: input in `controls.cpp`, drawing in `paint.cpp`.
3. An instance in the gallery (`main.cpp`).

## Differences from pxs-qt

- Slider: arrow keys, Home, and double-click to reset are new.
- Slider: the pointer's travel stops half a handle short of each end of the bar; an arrow moves at least by the last decimal shown.
- RangeKnob: Home resets.
- XYPad: double-click and Home reset.
- Escape during a drag restores the value from before it.
- A control made disabled or read-only during a gesture cancels it.
- A second press, a double-click or a typed value is ignored during a gesture.
- Read-only dims the accent and flattens the handles.
- Values are written and read the same way whatever the host's locale.
- A narrow slider gives its value at most 40 % of the width, and draws a long number smaller.
