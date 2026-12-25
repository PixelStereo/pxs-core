# pxs::ui and its gallery

`pxs-core::ui` holds widgets without a toolkit (`include/pxs/ui`). The gallery shows them on six pages (keys 1 to 6).

| Header | Widgets |
|---|---|
| `controls.h` | RangeKnob (also an encoder: `valueInside`), Slider, XYPad (`round` and `spring`: a joystick; `inertia`: it swings back) |
| `values.h` | Fader (slab or slim, lying or standing; `spring`: a pitch bend), Stepper, Readout, Meter, Graph, Led, Section |
| `choices.h` | Toggle, ChoiceButtons, ChoiceMenu, PushButton (hold or tap), TextBox |
| `multi.h` | PointsPad, MultiSlider, AdsrEditor, CurveEditor |
| `play.h` | RangeSlider, AngleDial, JogWheel, StepGrid, PadGrid, Piano, TapTempo, HoldButton |
| `color.h` | ColorSwatch, ColorPicker, GradientEditor |
| `surface.h` | Surface: what mouse, fingers and keyboard do to them |

## Build and run

Needs SDL3 and cairo (`brew install sdl3 cairo`). Only this demo depends on them.

```sh
cmake -S . -B build-ui -DPXS_CORE_BUILD_WIDGETS_DEMO=ON
cmake --build build-ui --target pxs_example_widgets
./build-ui/examples/widgets/pxs_example_widgets
./build-ui/examples/widgets/pxs_example_widgets --png gallery.png [--page n] --scale 2 [--light] [--disabled]
```

## The boundary

| pxs::ui | The host |
|---|---|
| Value, range, skew, snaps, gestures, cancel, double tap, focus | Events, translated to `Surface` calls |
| Geometry and the drawing, as a `DrawList` | The painter that replays it (`cairo_painter.cpp`) |
| Formatting and parsing a value (`textRect`, `commitText`) | Text entry, focus traversal, accessibility, menus |
| Which pointer to show (`cursor`) | Setting it |

A `Text` command never leaves its rect: the painter elides a label, and draws a value (`whole`) smaller.

## Mouse, touch and keyboard

A host feeds `Surface` (`surface.h`) and gets the same behaviour everywhere:

| | Mouse | Touch |
|---|---|---|
| Take | `down` / `move` / `up` with `Device::Mouse` | one `Modifiers::pointer` for each finger, `Device::Touch` |
| Reset | double click | double tap |
| Type a value | click it (`onType`) | tap it (`onType`) |
| Fine adjustment (ten times slower) | Alt + Shift | a second finger resting on the control |
| Coarse adjustment (ten times faster) | Shift | |
| Knob spread | drag its row, or Alt on the dial | drag its row |
| Steps | wheel | the stepper's buttons |
| Feedback | `hover` / `leave`, `cursor` | `onHaptic` |

A menu, a colour swatch and a text field act when the pointer leaves them inside; dragged away, nothing happens. Keys go to
`key` and `focusNext`: the focus ring shows only once the keyboard is used.

The host also:

- calls `tick(seconds)` at each frame, and keeps drawing while `animating()` (a held stepper, a tap, a flash, a meter);
- opens what `onRequest` asks for (a menu, the colour sheet, a text entry) and answers with `choose` or `commitText`;
- makes `onHaptic` felt, where the device can.

`CurveEditor` reads its keys with `pxs::core::timeline` (easings, `kBezier`, `kHold`). Bézier handles behave as in
pxs-qt: dragging one turns the other one of its key (Alt: alone), a double click makes them automatic. It edits no
colour keys, event keys or "current value" first key.

`PointsPad` is one gesture from the first finger down to the last up; `changed()` and `onBallUp` say which ball.

A widget holds its value, or reads and writes it through `Number::binding`. `onEdit` brackets each gesture (`Begin`,
`Update`, `End` or `Cancel`), which is the application's undo step. Writes from outside (`setValue`) are never signalled.

## Cost

The first page (9 widgets, 1520 x 1040 pixels) takes about 6 ms to draw with cairo on an Apple Silicon Mac, a knob
about 0.6 ms: the baseline to compare against.

## A new widget

1. Its tests in `test/ui_test.cpp` or `test/ui_widgets_test.cpp`: input trace in, values and gestures out.
2. A `Control` in `include/pxs/ui`, its input and drawing in `src/ui` (`look.h` holds what the drawings share).
3. An instance in the gallery (`gallery.cpp`).

## Differences from pxs-qt

- Slider: Shift drags ten times faster and Alt + Shift ten times slower, relative to where the value is.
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
