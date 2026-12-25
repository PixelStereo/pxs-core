// SPDX-License-Identifier: AGPL-3.0-only OR LicenseRef-PixelStereo-Commercial
import 'dart:convert';
import 'dart:ffi' as ffi;

import 'package:ffi/ffi.dart';

import 'bindings.g.dart';
import 'native.dart';

// The order of the header's enums: an index is the C value.

/// `pxs_ui_kind`.
enum PxsUiKind {
  knob,
  slider,
  fader,
  stepper,
  readout,
  meter,
  graph,
  led,
  toggle,
  choiceButtons,
  choiceMenu,
  pushButton,
  textBox,
  xyPad,
  pointsPad,
  multiSlider,
  adsr,
  curve,
  colorSwatch,
  colorPicker,
  section,
  fadeProgress,
  rangeSlider,
  angle,
  jog,
  stepGrid,
  pads,
  piano,
  tapTempo,
  holdButton,
  gradient,
}

/// `pxs_ui_option`.
enum PxsUiOption {
  vertical,
  slim,
  showValue,
  tap,
  spread,
  valueInside,
  travel,
  ticks,
  origin,
  horizontal,
  seconds,
  field,
  spring,
  round,
  detents,
  rows,
  columns,
  playhead,
  single,
  firstNote,
  keys,
  velocity,
  minSpan,
  follow,
  inertia,
}

/// `pxs_ui_key_code`.
enum PxsUiKey { left, right, up, down, reset, escape, activate }

/// What the host's pointer should show.
enum PxsUiCursor { basic, vertical, horizontal, cross, text, hand }

enum PxsUiEventKind { edit, haptic, request, type, text, ballUp }

/// The `value` of an edit event.
enum PxsUiEdit { begin, update, end, cancel }

/// The `value` of a request event.
enum PxsUiRequest { menu, colorSheet, text }

enum PxsUiCommandKind { fillRect, strokeRect, fillCircle, arc, line, text, path, clipPush, clipPop }

enum PxsUiPaintKind { solid, linear, radial }

enum PxsUiAlign { left, center, right }

class PxsUiEvent {
  const PxsUiEvent(this.kind, this.control, this.value, this.index);
  final PxsUiEventKind kind;
  final int control, value, index;
}

/// One drawing command, as `pxs/ui/draw.h` describes it. Colours are 0xAARRGGBB.
class PxsUiCommand {
  PxsUiCommand._(pxs_ui_command c, pxs_ui_frame f)
    : kind = PxsUiCommandKind.values[c.kind],
      paintKind = PxsUiPaintKind.values[c.paint_kind],
      align = PxsUiAlign.values[c.align],
      bold = c.bold != 0,
      whole = c.whole != 0,
      lines = c.lines,
      colorFrom = c.color_from,
      colorTo = c.color_to,
      stops = [for (var i = 0; i < c.stop_count; i++) (f.stops[c.stop_first + i].at, f.stops[c.stop_first + i].color)],
      points = [
        for (var i = 0; i < c.point_count; i++)
          (f.points[2 * (c.point_first + i)], f.points[2 * (c.point_first + i) + 1]),
      ],
      text = c.text_size == 0
          ? ''
          : const Utf8Codec(
              allowMalformed: true,
            ).decode((f.text + c.text_first).cast<ffi.Uint8>().asTypedList(c.text_size)),
      x = c.x,
      y = c.y,
      w = c.w,
      h = c.h,
      centerX = c.center_x,
      centerY = c.center_y,
      fromX = c.from_x,
      fromY = c.from_y,
      toX = c.to_x,
      toY = c.to_y,
      radius = c.radius,
      width = c.width,
      start = c.start,
      sweep = c.sweep,
      size = c.size,
      ax = c.ax,
      ay = c.ay,
      bx = c.bx,
      by = c.by,
      paintRadius = c.paint_radius;

  final PxsUiCommandKind kind;
  final PxsUiPaintKind paintKind;
  final PxsUiAlign align;
  final bool bold, whole;
  final int lines, colorFrom, colorTo;
  final List<(double, int)> stops;
  final List<(double, double)> points;
  final String text;
  final double x, y, w, h, centerX, centerY, fromX, fromY, toX, toY, radius, width, start, sweep, size;
  final double ax, ay, bx, by, paintRadius;
}

/// A surface of pxs-core's shared widgets (`pxs::ui`): controls, what the hand does to them, and what they draw. The application's
/// model owns the values: after an input call, [takeEvents], then read the values with [values]. Provisional, as the C interface is.
class PxsUi implements ffi.Finalizable {
  PxsUi() : _ui = Pxs.bindings.pxs_ui_new() {
    if (_ui == ffi.nullptr) throw PxsException(-5, 'pxs_ui_new failed');
    _finalizer.attach(this, _ui.cast(), detach: this);
  }

  static final _finalizer = ffi.NativeFinalizer(Pxs.bindings.addresses.pxs_ui_free.cast());
  static PxsBindings get _b => Pxs.bindings;

  ffi.Pointer<pxs_ui> _ui;

  ffi.Pointer<pxs_ui> get _p => _ui == ffi.nullptr ? throw StateError('PxsUi is disposed') : _ui;

  void dispose() {
    if (_ui == ffi.nullptr) return;
    _finalizer.detach(this);
    _b.pxs_ui_free(_ui);
    _ui = ffi.nullptr;
  }

  static int _check(int status, String what) => status < 0 ? throw PxsException(status, what) : status;

  int add(PxsUiKind kind, {String? label}) {
    final id = _check(_b.pxs_ui_add(_p, kind.index), 'adding a $kind');
    if (label != null) setLabel(id, label);
    return id;
  }

  void remove(int control) {
    _check(_b.pxs_ui_remove(_p, control), 'removing');
    _choices.remove(control);
  }

  void setBounds(int control, double x, double y, double w, double h) =>
      _check(_b.pxs_ui_set_bounds(_p, control, x, y, w, h), 'setting bounds');

  void setLabel(int control, String label) => using((arena) {
    _check(_b.pxs_ui_set_label(_p, control, label.toNativeUtf8(allocator: arena).cast()), 'setting a label');
  });

  final Map<int, List<String>> _choices = {};

  /// What [setChoices] last gave the control.
  List<String> choices(int control) => _choices[control] ?? const [];

  void setChoices(int control, List<String> choices) => using((arena) {
    final list = arena<ffi.Pointer<ffi.Char>>(choices.isEmpty ? 1 : choices.length);
    for (var i = 0; i < choices.length; i++) {
      list[i] = choices[i].toNativeUtf8(allocator: arena).cast();
    }
    _check(_b.pxs_ui_set_choices(_p, control, list, choices.length), 'setting choices');
    _choices[control] = List.unmodifiable(choices);
  });

  /// The range of the i-th number of a control.
  void setRange(
    int control,
    double min,
    double max, {
    int number = 0,
    double defaultValue = 0,
    double step = 0,
    double skew = 1,
    int decimals = 2,
    bool whole = false,
    String suffix = '',
  }) => using((arena) {
    final r = arena<pxs_ui_range>();
    r.ref
      ..min = min
      ..max = max
      ..default_value = defaultValue
      ..step = step
      ..skew = skew
      ..decimals = decimals
      ..whole = whole ? 1 : 0
      ..suffix = suffix.toNativeUtf8(allocator: arena).cast();
    _check(_b.pxs_ui_set_range(_p, control, number, r), 'setting a range');
  });

  /// Writes from outside: never an event.
  void setValues(int control, List<double> values) => using((arena) {
    final v = arena<ffi.Double>(values.isEmpty ? 1 : values.length);
    for (var i = 0; i < values.length; i++) {
      v[i] = values[i];
    }
    _check(_b.pxs_ui_set_values(_p, control, v, values.length), 'setting values');
  });

  List<double> values(int control) => using((arena) {
    final count = _check(_b.pxs_ui_get_values(_p, control, ffi.nullptr, 0), 'reading values');
    final v = arena<ffi.Double>(count == 0 ? 1 : count);
    _b.pxs_ui_get_values(_p, control, v, count);
    return [for (var i = 0; i < count; i++) v[i]];
  });

  void setText(int control, String text) => using((arena) {
    _check(_b.pxs_ui_set_text(_p, control, text.toNativeUtf8(allocator: arena).cast()), 'setting a text');
  });

  /// What a text entry on the control starts from.
  String text(int control) {
    final p = _b.pxs_ui_text(_p, control);
    if (p == ffi.nullptr) return '';
    final s = p.cast<Utf8>().toDartString();
    _b.pxs_free(p.cast());
    return s;
  }

  void setFlags(int control, {bool enabled = true, bool readOnly = false}) =>
      _check(_b.pxs_ui_set_flags(_p, control, enabled ? 1 : 0, readOnly ? 1 : 0), 'setting flags');

  /// 0xAARRGGBB; 0: the theme's.
  void setAccent(int control, int color) => _check(_b.pxs_ui_set_accent(_p, control, color), 'setting an accent');

  /// One ball of a points pad, 0xAARRGGBB; 0: its own hue. The balls are those [setValues] last gave.
  void setBallColor(int control, int ball, int color) =>
      _check(_b.pxs_ui_set_ball_color(_p, control, ball, color), 'setting a ball\'s colour');

  void setOption(int control, PxsUiOption option, double value) =>
      _check(_b.pxs_ui_set_option(_p, control, option.index, value), 'setting $option');

  void flash(int control) => _check(_b.pxs_ui_flash(_p, control), 'flashing');

  bool choose(int control, int index) => _check(_b.pxs_ui_choose(_p, control, index), 'choosing') > 0;

  /// The colour a sheet is for, r, g, b: a swatch's, a picker's, or the selected one of a gradient.
  List<double> color(int control) => using((arena) {
    final out = arena<ffi.Double>(3);
    _check(_b.pxs_ui_get_color(_p, control, out), 'reading a colour');
    return [out[0], out[1], out[2]];
  });

  bool chooseColor(int control, double r, double g, double b) =>
      _check(_b.pxs_ui_choose_color(_p, control, r, g, b), 'choosing a colour') > 0;

  bool commitText(int control, String typed) => using((arena) {
    return _check(
          _b.pxs_ui_commit_text(_p, control, typed.toNativeUtf8(allocator: arena).cast()),
          'committing a text',
        ) >
        0;
  });

  /// x, y, width, height of where the value is typed; all 0 for a control that takes no text.
  (double, double, double, double) textRect(int control) => using((arena) {
    final r = arena<ffi.Double>(4);
    _check(_b.pxs_ui_text_rect(_p, control, r), 'reading a text rect');
    return (r[0], r[1], r[2], r[3]);
  });

  static int _mask(bool fine, bool alt) => (fine ? 1 : 0) | (alt ? 2 : 0);

  bool down(
    double x,
    double y,
    double seconds, {
    bool touch = false,
    int pointer = 0,
    bool fine = false,
    bool alt = false,
  }) => _check(_b.pxs_ui_down(_p, x, y, seconds, touch ? 1 : 0, pointer, _mask(fine, alt)), 'down') > 0;

  /// A right click: the control under it goes back to its default. False when there is nothing to reset there.
  bool secondary(double x, double y) => _check(_b.pxs_ui_secondary(_p, x, y), 'secondary') > 0;

  bool move(double x, double y, {int pointer = 0, bool fine = false, bool alt = false}) =>
      _check(_b.pxs_ui_move(_p, x, y, pointer, _mask(fine, alt)), 'move') > 0;

  bool up(double x, double y, double seconds, {int pointer = 0, bool fine = false, bool alt = false}) =>
      _check(_b.pxs_ui_up(_p, x, y, seconds, pointer, _mask(fine, alt)), 'up') > 0;

  /// A lost pointer (null: all of them): its gesture is undone.
  void cancel([int? pointer]) => _b.pxs_ui_cancel(_p, pointer ?? -1);

  void hover(double x, double y) => _b.pxs_ui_hover(_p, x, y);
  void leave() => _b.pxs_ui_leave(_p);

  bool wheel(double x, double y, double steps, {bool fine = false, bool alt = false}) =>
      _check(_b.pxs_ui_wheel(_p, x, y, steps, _mask(fine, alt)), 'wheel') > 0;

  bool key(PxsUiKey key, {bool fine = false, bool alt = false}) =>
      _check(_b.pxs_ui_press_key(_p, key.index, _mask(fine, alt)), 'key') > 0;

  void focusNext({bool backwards = false}) => _b.pxs_ui_focus_next(_p, backwards ? 1 : 0);
  void blur() => _b.pxs_ui_blur(_p);

  /// The focused control, 0: none.
  int get focus => _b.pxs_ui_focus(_p);

  int controlAt(double x, double y) => _b.pxs_ui_control_at(_p, x, y);
  PxsUiCursor cursor(double x, double y) => PxsUiCursor.values[_b.pxs_ui_cursor(_p, x, y)];

  /// True when something looks different.
  bool tick(double seconds) => _check(_b.pxs_ui_tick(_p, seconds), 'tick') > 0;
  bool get animating => _b.pxs_ui_animating(_p) != 0;

  /// What happened since the last call, oldest first.
  List<PxsUiEvent> takeEvents() => using((arena) {
    final e = arena<pxs_ui_event>();
    final events = <PxsUiEvent>[];
    while (_b.pxs_ui_poll(_p, e) == 1) {
      events.add(PxsUiEvent(PxsUiEventKind.values[e.ref.kind], e.ref.control, e.ref.value, e.ref.index));
    }
    return events;
  });

  /// 0: graphite, 1: porcelain.
  void setThemePreset(int preset) => using((arena) {
    final t = arena<pxs_ui_theme>();
    _check(_b.pxs_ui_theme_preset(preset, t), 'reading a theme');
    _check(_b.pxs_ui_set_theme(_p, t), 'setting a theme');
  });

  /// The controls that look different from the last call ([all]: every one), by id, with what to draw.
  Map<int, List<PxsUiCommand>> paint({bool all = false}) {
    final p = _b.pxs_ui_paint(_p, all ? 1 : 0);
    if (p == ffi.nullptr) throw PxsException(-5, 'painting failed');
    final f = p.ref;
    return {
      for (var i = 0; i < f.drawing_count; i++)
        f.drawings[i].control: [
          for (var k = 0; k < f.drawings[i].command_count; k++)
            PxsUiCommand._(f.commands[f.drawings[i].first_command + k], f),
        ],
    };
  }
}
