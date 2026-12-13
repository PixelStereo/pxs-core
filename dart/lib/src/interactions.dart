// SPDX-License-Identifier: AGPL-3.0-only OR LicenseRef-PixelStereo-Commercial
import 'dart:convert';
import 'dart:ffi' as ffi;

import 'package:ffi/ffi.dart';

import 'bindings.g.dart';
import 'dmx_midi_websocket.dart' show MidiKind;
import 'native.dart';
import 'tree.dart' show ParameterType;

/// Where an interaction's value comes from (the same order as the C interface's).
enum InteractionSource { keyboard, midi, osc, internal, audio, device }

/// What is at an address of a holder, as the interactions need it.
class InteractionInfo {
  const InteractionInfo(
    this.type, {
    this.readable = true,
    this.writable = true,
    this.min = 0,
    this.max = 1,
    this.step = 0.01,
    this.choices = const [],
    this.colorComponent = -1,
    this.pointComponent = -1,
  });
  final ParameterType type;
  final bool readable, writable;
  final double min, max, step;

  /// A choice's keys.
  final List<String> choices;

  /// The colour (r, g, b, a: 0..3) or the point (x, y: 0..1) it is a component of; -1: none.
  final int colorComponent, pointComponent;
}

/// What the interactions ask of the application: what is at an address of a holder (an id: a device, a layer…; 0 is the application's
/// own), its value now, how a value is written there. [info], [read] and [write] are needed; the other members are hooks whose defaults do
/// nothing (or let the value be written at once). Called only from inside a call of [PxsInteractions] (a step, a load…), on its isolate.
abstract class InteractionHost {
  /// What is at that address; null: nothing.
  InteractionInfo? info(int holder, String path);

  /// Its value now as a number (a number, a switch 0 / 1, a choice's index); null: nothing there.
  double? read(int holder, String path);

  /// Writes a value: a double (a number), a bool (a switch), a String (a choice's key); null fires an action. True when written.
  bool write(int holder, String path, Object? value);

  /// False: a holder not written now (a locked layer).
  bool writable(int holder) => true;

  /// An interaction wrote there (a fade running on it lets go).
  void written(int holder, String path) {}

  /// True when [path] of holder 0 is an output of the application's own (a device, OSC, DMX…), written or not.
  bool writeOutput(String path, double value, bool action) => false;

  /// True: that output is written each frame, even unchanged.
  bool rewritesEachFrame(String path) => false;

  /// An Action's consequence that sets a value: true when the application did it (a ramp over [time] seconds, eased by [curve]); false
  /// lets it be written at once.
  bool runConsequence(int holder, String path, double value, double time, int curve, double sourceValue) => false;

  /// An Action's OSC message: "host:port", its address, its arguments as a JSON array ("$value" standing for the source's value).
  void sendOsc(String destination, String address, String argumentsJson, double sourceValue) {}

  /// The sound: [input] false is the program mix, true the live input.
  double audioBand(bool input, double lowHz, double highHz) => 0;
  double audioLevel(bool input) => 0;
  double audioOnset(bool input) => 0;

  /// The four numbers of an ADSR control (attack, decay, sustain, release); null: none of that key.
  List<double>? adsr(String key) => null;

  /// An Action's answer changed.
  void fired(int interaction, bool met) {}
}

/// What came in from a source.
class InteractionEvent {
  InteractionEvent(
    this.source, {
    this.address = '',
    this.port = '',
    this.channel = 0,
    this.message = MidiKind.controlChange,
    this.number = 0,
    this.argument = 0,
    this.value = 0,
    this.color,
    this.holder = 0,
  }) : assert(color == null || color.length == 3 || color.length == 4);
  final InteractionSource source;

  /// A key's name ("Space"), an OSC address, an Internal control's path.
  final String address;

  /// MIDI: the input it came from.
  final String port;
  final int channel, number, argument;
  final MidiKind message; // the same order as the C interface's: CC, note, pitch bend, program
  final double value;
  final int holder;

  /// A whole colour (an OSC 'r', an RGB / RGBA tuple), 0..1 a channel.
  final List<double>? color;
}

/// The interactions of an application, run by pxs-core: a value driven from outside (a key, MIDI, OSC, the sound) or by another value
/// (a timeline's track), through shared filters, then to one target or (the graph) to several. The interactions, their groups and the
/// graph are JSON. Not thread safe: one isolate. Call [dispose] when done.
///
/// ```dart
/// final interactions = PxsInteractions(myHost);
/// interactions.load(saved);                 // {"interactions": […], "interaction_graph": {…}}
/// interactions.feed(InteractionEvent(InteractionSource.osc, address: '/fader/1', value: 0.5));
/// interactions.step(1 / 60);                // each frame: the targets are written through myHost
/// ```
class PxsInteractions {
  PxsInteractions(this.host) {
    _callables.addAll([
      _infoCallable = ffi.NativeCallable<pxs_interaction_info_fnFunction>.isolateLocal(_info, exceptionalReturn: 0),
      _readCallable = ffi.NativeCallable<pxs_interaction_read_fnFunction>.isolateLocal(_read, exceptionalReturn: 0),
      _writeCallable = ffi.NativeCallable<pxs_interaction_write_fnFunction>.isolateLocal(_write, exceptionalReturn: 0),
      _writableCallable = ffi.NativeCallable<pxs_interaction_holder_fnFunction>.isolateLocal(
        (ffi.Pointer<ffi.Void> _, int holder) => host.writable(holder) ? 1 : 0,
        exceptionalReturn: 1,
      ),
      _writtenCallable = ffi.NativeCallable<pxs_interaction_written_fnFunction>.isolateLocal(
        (ffi.Pointer<ffi.Void> _, int holder, ffi.Pointer<ffi.Char> path) => host.written(holder, _text(path)),
      ),
      _outputCallable = ffi.NativeCallable<pxs_interaction_output_fnFunction>.isolateLocal(
        (ffi.Pointer<ffi.Void> _, ffi.Pointer<ffi.Char> path, double value, int action) =>
            host.writeOutput(_text(path), value, action != 0) ? 1 : 0,
        exceptionalReturn: 0,
      ),
      _eachFrameCallable = ffi.NativeCallable<pxs_interaction_path_fnFunction>.isolateLocal(
        (ffi.Pointer<ffi.Void> _, ffi.Pointer<ffi.Char> path) => host.rewritesEachFrame(_text(path)) ? 1 : 0,
        exceptionalReturn: 0,
      ),
      _consequenceCallable = ffi.NativeCallable<pxs_interaction_consequence_fnFunction>.isolateLocal(
        (ffi.Pointer<ffi.Void> _, int holder, ffi.Pointer<ffi.Char> path, double value, double time, int curve, double source) =>
            host.runConsequence(holder, _text(path), value, time, curve, source) ? 1 : 0,
        exceptionalReturn: 0,
      ),
      _oscCallable = ffi.NativeCallable<pxs_interaction_osc_fnFunction>.isolateLocal(
        (ffi.Pointer<ffi.Void> _, ffi.Pointer<ffi.Char> destination, ffi.Pointer<ffi.Char> address, ffi.Pointer<ffi.Char> arguments,
                double source) =>
            host.sendOsc(_text(destination), _text(address), _text(arguments), source),
      ),
      _bandCallable = ffi.NativeCallable<pxs_interaction_band_fnFunction>.isolateLocal(
        (ffi.Pointer<ffi.Void> _, int input, double low, double high) => host.audioBand(input != 0, low, high),
        exceptionalReturn: 0.0,
      ),
      _levelCallable = ffi.NativeCallable<pxs_interaction_audio_fnFunction>.isolateLocal(
        (ffi.Pointer<ffi.Void> _, int input) => host.audioLevel(input != 0),
        exceptionalReturn: 0.0,
      ),
      _onsetCallable = ffi.NativeCallable<pxs_interaction_audio_fnFunction>.isolateLocal(
        (ffi.Pointer<ffi.Void> _, int input) => host.audioOnset(input != 0),
        exceptionalReturn: 0.0,
      ),
      _adsrCallable = ffi.NativeCallable<pxs_interaction_adsr_fnFunction>.isolateLocal(_adsr, exceptionalReturn: 0),
      _firedCallable = ffi.NativeCallable<pxs_interaction_fired_fnFunction>.isolateLocal(
        (ffi.Pointer<ffi.Void> _, int interaction, int met) => host.fired(interaction, met != 0),
      ),
    ]);
    _runner = using((arena) {
      final h = arena<pxs_interaction_host>();
      final r = h.ref;
      r.size = ffi.sizeOf<pxs_interaction_host>();
      r.user = ffi.nullptr;
      r.info = _infoCallable.nativeFunction;
      r.read = _readCallable.nativeFunction;
      r.write = _writeCallable.nativeFunction;
      r.writable = _writableCallable.nativeFunction;
      r.written = _writtenCallable.nativeFunction;
      r.write_output = _outputCallable.nativeFunction;
      r.rewrites_each_frame = _eachFrameCallable.nativeFunction;
      r.run_consequence = _consequenceCallable.nativeFunction;
      r.send_osc = _oscCallable.nativeFunction;
      r.audio_band = _bandCallable.nativeFunction;
      r.audio_level = _levelCallable.nativeFunction;
      r.audio_onset = _onsetCallable.nativeFunction;
      r.adsr = _adsrCallable.nativeFunction;
      r.fired = _firedCallable.nativeFunction;
      return _b.pxs_interactions_new(h);
    });
    if (_runner == ffi.nullptr) {
      _close();
      throw PxsException(-5, 'cannot make the interactions');
    }
  }

  final InteractionHost host;
  late final ffi.Pointer<pxs_interactions> _runner;
  bool _disposed = false;
  final List<ffi.NativeCallable<dynamic>> _callables = [];
  late final ffi.NativeCallable<pxs_interaction_info_fnFunction> _infoCallable;
  late final ffi.NativeCallable<pxs_interaction_read_fnFunction> _readCallable;
  late final ffi.NativeCallable<pxs_interaction_write_fnFunction> _writeCallable;
  late final ffi.NativeCallable<pxs_interaction_holder_fnFunction> _writableCallable;
  late final ffi.NativeCallable<pxs_interaction_written_fnFunction> _writtenCallable;
  late final ffi.NativeCallable<pxs_interaction_output_fnFunction> _outputCallable;
  late final ffi.NativeCallable<pxs_interaction_path_fnFunction> _eachFrameCallable;
  late final ffi.NativeCallable<pxs_interaction_consequence_fnFunction> _consequenceCallable;
  late final ffi.NativeCallable<pxs_interaction_osc_fnFunction> _oscCallable;
  late final ffi.NativeCallable<pxs_interaction_band_fnFunction> _bandCallable;
  late final ffi.NativeCallable<pxs_interaction_audio_fnFunction> _levelCallable;
  late final ffi.NativeCallable<pxs_interaction_audio_fnFunction> _onsetCallable;
  late final ffi.NativeCallable<pxs_interaction_adsr_fnFunction> _adsrCallable;
  late final ffi.NativeCallable<pxs_interaction_fired_fnFunction> _firedCallable;
  // The keys of the last choice told, held until the next one (the runner copies them when the callback returns)
  final List<ffi.Pointer<ffi.Char>> _choices = [];
  ffi.Pointer<ffi.Pointer<ffi.Char>> _choiceList = ffi.nullptr;

  PxsBindings get _b => Pxs.bindings;

  void _alive() {
    if (_disposed) throw StateError('the interactions were disposed');
  }

  // A call into the native runner, during which the host may be called (a value written reaches the application's own code). A [dispose]
  // asked from there waits for the outermost call to return: the runner is not freed under itself.
  int _calls = 0;
  bool _releaseAfter = false;
  T _inside<T>(T Function() call) {
    _calls++;
    try {
      return call();
    } finally {
      if (--_calls == 0 && _releaseAfter) _release();
    }
  }

  // What the runner answers to a change asked while it steps (from the host): refused, nothing done
  static const int _refused = -4;
  PxsException _failed(int status, String otherwise) =>
      PxsException(status, status == _refused ? 'the interactions cannot be changed while they step' : otherwise);

  static String _text(ffi.Pointer<ffi.Char> p) => p == ffi.nullptr ? '' : p.cast<Utf8>().toDartString();

  static String? _take(ffi.Pointer<ffi.Char> p) {
    if (p == ffi.nullptr) return null;
    final s = p.cast<Utf8>().toDartString();
    Pxs.bindings.pxs_free(p.cast());
    return s;
  }

  void _freeChoices() {
    for (final p in _choices) {
      malloc.free(p);
    }
    _choices.clear();
    if (_choiceList != ffi.nullptr) malloc.free(_choiceList);
    _choiceList = ffi.nullptr;
  }

  int _info(ffi.Pointer<ffi.Void> _, int holder, ffi.Pointer<ffi.Char> path, ffi.Pointer<pxs_interaction_info> out) {
    _freeChoices();
    final info = host.info(holder, _text(path));
    if (info == null) return 0;
    final r = out.ref;
    r.type = info.type.index;
    r.access = (info.readable ? 1 : 0) | (info.writable ? 2 : 0);
    r.min = info.min;
    r.max = info.max;
    r.step = info.step;
    r.color_component = info.colorComponent;
    r.point_component = info.pointComponent;
    if (info.choices.isNotEmpty) {
      _choiceList = malloc<ffi.Pointer<ffi.Char>>(info.choices.length);
      for (var i = 0; i < info.choices.length; i++) {
        final key = info.choices[i].toNativeUtf8().cast<ffi.Char>();
        _choices.add(key);
        _choiceList[i] = key;
      }
      r.choices = _choiceList.cast();
      r.choice_count = info.choices.length;
    }
    return 1;
  }

  int _read(ffi.Pointer<ffi.Void> _, int holder, ffi.Pointer<ffi.Char> path, ffi.Pointer<ffi.Double> out) {
    final v = host.read(holder, _text(path));
    if (v == null) return 0;
    out.value = v;
    return 1;
  }

  int _write(ffi.Pointer<ffi.Void> _, int holder, ffi.Pointer<ffi.Char> path, ffi.Pointer<pxs_value> value) =>
      host.write(holder, _text(path), readValue(value)) ? 1 : 0;

  int _adsr(ffi.Pointer<ffi.Void> _, ffi.Pointer<ffi.Char> key, ffi.Pointer<ffi.Double> out) {
    final v = host.adsr(_text(key));
    if (v == null || v.length < 4) return 0;
    for (var i = 0; i < 4; i++) {
      out[i] = v[i];
    }
    return 1;
  }

  /// The whole document ({"interactions": […], "interaction_groups": […], "interaction_graph": {…}}), all or nothing: throws
  /// [PxsException] (with why) and changes nothing when it is not one, is past a limit, or its graph does not compile.
  void load(String json) {
    _alive();
    _inside(() => using((arena) {
      final error = arena<ffi.Pointer<ffi.Char>>();
      final status = _b.pxs_interactions_load(_runner, json.toNativeUtf8(allocator: arena).cast(), error);
      final why = _take(error.value);
      if (status != 0) throw _failed(status, why ?? 'cannot load the interactions');
    }));
  }

  /// The document, as [load] takes it.
  String save() {
    _alive();
    return _take(_b.pxs_interactions_save(_runner)) ?? (throw PxsException(-5, 'cannot save the interactions'));
  }

  /// One interaction as JSON: replaces the one of its id, or is added. Its id.
  int set(String interactionJson) {
    _alive();
    return _inside(() => using((arena) {
      final id = arena<ffi.Uint64>();
      final status = _b.pxs_interactions_set(_runner, interactionJson.toNativeUtf8(allocator: arena).cast(), id);
      if (status != 0) throw _failed(status, 'not an interaction');
      return id.value;
    }));
  }

  /// False: no interaction of that id (or the runner is stepping and the host asked: nothing is done).
  bool remove(int id) {
    _alive();
    return _inside(() => _b.pxs_interactions_remove(_runner, id) == 0);
  }

  /// The graph as JSON ({"version": 1, "nodes": […], "edges": […]}): throws [PxsException] (with why) when it is not a valid one.
  void setGraph(String json) {
    _alive();
    _inside(() => using((arena) {
      final error = arena<ffi.Pointer<ffi.Char>>();
      final status = _b.pxs_interactions_set_graph(_runner, json.toNativeUtf8(allocator: arena).cast(), error);
      final why = _take(error.value);
      if (status != 0) throw _failed(status, why ?? 'not a graph');
    }));
  }

  /// A source's value (the host is not called: it is read at the next [step]).
  void feed(InteractionEvent event) {
    _alive();
    using((arena) {
      final e = arena<pxs_interaction_event>();
      final r = e.ref;
      r.source = event.source.index;
      r.address = event.address.toNativeUtf8(allocator: arena).cast();
      r.port = event.port.toNativeUtf8(allocator: arena).cast();
      r.channel = event.channel;
      r.message = event.message.index;
      r.number = event.number;
      r.argument = event.argument;
      r.value = event.value;
      final color = event.color;
      for (var i = 0; i < 4; i++) {
        r.color[i] = color != null && i < color.length ? color[i] : (i == 3 ? 1.0 : 0.0);
      }
      r.color_components = color?.length ?? 0;
      r.holder = event.holder;
      final status = _b.pxs_interactions_feed(_runner, e);
      if (status != 0) throw PxsException(status, 'not an event');
    });
  }

  /// An Internal Action follows an application's control ("control/…"): each value, as an event.
  void feedControl(String path, double value) {
    _alive();
    using((arena) => _b.pxs_interactions_feed_control(_runner, path.toNativeUtf8(allocator: arena).cast(), value));
  }

  /// One frame of [dt] seconds: the chains step and their targets are written through [host].
  void step(double dt) {
    _alive();
    final status = _inside(() => _b.pxs_interactions_step(_runner, dt));
    if (status != 0) throw PxsException(status, 'cannot step by $dt');
  }

  /// Every chain starts again (refused, nothing done, while the runner steps).
  void reset() {
    _alive();
    _inside(() => _b.pxs_interactions_reset(_runner));
  }

  /// Learning: the sources heard are kept (only of [kind] when given), for [takeLearned].
  void setLearning(bool on, [InteractionSource? kind]) {
    _alive();
    _b.pxs_interactions_set_learning(_runner, on ? 1 : 0, kind?.index ?? -1);
  }

  /// The distinct sources heard, once [settleSeconds] of steps have passed since the first; empty before.
  List<Map<String, dynamic>> takeLearned([double settleSeconds = 0.3]) {
    _alive();
    final text = _take(_b.pxs_interactions_take_learned(_runner, settleSeconds)) ?? '[]';
    return (jsonDecode(text) as List).cast<Map<String, dynamic>>();
  }

  /// The live numbers of each interaction (id, input, output, curve_input, met, stages; y_… for an XY one), sorted by id.
  List<Map<String, dynamic>> levels() {
    _alive();
    final text = _take(_b.pxs_interactions_levels(_runner)) ?? '[]';
    return (jsonDecode(text) as List).cast<Map<String, dynamic>>();
  }

  /// A Mapping's last result (after its shared filters only, with [shared]); null: none yet.
  double? output(int id, {bool shared = false}) {
    _alive();
    return using((arena) {
      final out = arena<ffi.Double>();
      return _b.pxs_interactions_output(_runner, id, shared ? 1 : 0, out) == 1 ? out.value : null;
    });
  }

  /// True: an enabled OSC source listens to that address.
  bool oscClaimed(String address) {
    _alive();
    return using((arena) => _b.pxs_interactions_osc_claimed(_runner, address.toNativeUtf8(allocator: arena).cast()) == 1);
  }

  /// True: an enabled MIDI source, or learning (the MIDI inputs are to be opened).
  bool get wantsMidi {
    _alive();
    return _b.pxs_interactions_wants_midi(_runner) == 1;
  }

  /// The events cut from a flood.
  int get dropped {
    _alive();
    return _b.pxs_interactions_dropped(_runner);
  }

  void _close() {
    for (final c in _callables) {
      c.close();
    }
    _callables.clear();
    _freeChoices();
  }

  /// Frees the native runner and the callbacks (once the call the host is in, if it asks from there, has returned).
  void dispose() {
    if (_disposed) return;
    _disposed = true;
    if (_calls > 0) {
      _releaseAfter = true;
      return;
    }
    _release();
  }

  void _release() {
    _b.pxs_interactions_free(_runner);
    _close();
  }
}
