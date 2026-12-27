// SPDX-License-Identifier: AGPL-3.0-only OR LicenseRef-PixelStereo-Commercial
import 'dart:convert';
import 'dart:ffi' as ffi;
import 'dart:typed_data';

import 'package:ffi/ffi.dart';

import 'bindings.g.dart';
import 'native.dart';

ffi.Pointer<ffi.Char> _text(String s, Arena arena) => s.toNativeUtf8(allocator: arena).cast();

/// A JSON text the library returned, decoded and freed. Null for none.
Object? _json(ffi.Pointer<ffi.Char> p) {
  if (p == ffi.nullptr) return null;
  try {
    return jsonDecode(readText(p));
  } finally {
    Pxs.bindings.pxs_free(p.cast());
  }
}

/// The controls of a page, as pxs-core reads, saves and edits them (pxs/core/controls/control.h). A control is its JSON object.
class PxsControls {
  PxsControls._();

  /// [control] read whole: what is of the wrong type is the default, a number is brought within its bounds, what is not a control's is
  /// left out.
  static Map<String, dynamic> read(Map<String, dynamic> control) => using((arena) {
        final out = _json(Pxs.bindings.pxs_control_read(_text(jsonEncode(control), arena)));
        if (out == null) throw PxsException(-1, 'not a control');
        return out as Map<String, dynamic>;
      });

  /// [control] after what a page changed of its settings ([props]: the "edit" message's), kept within bounds.
  static Map<String, dynamic> edit(Map<String, dynamic> control, Map<String, dynamic> props) => using((arena) {
        final out = _json(Pxs.bindings.pxs_control_edit(_text(jsonEncode(control), arena), _text(jsonEncode(props), arena)));
        if (out == null) throw PxsException(-1, 'not a control');
        return out as Map<String, dynamic>;
      });

  /// The controls read, in the same order, with the groups that are missing or hold themselves put right.
  static List<Map<String, dynamic>> tidy(List<Map<String, dynamic>> controls) => using((arena) {
        final out = _json(Pxs.bindings.pxs_controls_tidy(_text(jsonEncode(controls), arena)));
        if (out == null) throw PxsException(-1, 'not a list of controls');
        return (out as List).cast<Map<String, dynamic>>();
      });

  /// What the filter editor of a tile offers.
  static Map<String, dynamic> filterCatalog() => _json(Pxs.bindings.pxs_control_filter_catalog())! as Map<String, dynamic>;
}

/// What a [PxsControlHub] asks its transport to write to a connection; [close]: then close it.
class PxsHubOutput {
  const PxsHubOutput(this.client, this.bytes, this.close);
  final int client;
  final Uint8List bytes;
  final bool close;
}

/// The server of a controls page without its sockets (pxs/core/controls/hub.h): HTTP, the code, the origin, the WebSocket, how fast a
/// client may talk, what each has been told. The application opens the port and moves the bytes; it says what the controls are, and does
/// what the [messages] ask. Times are milliseconds that only go forward. After any call, write [drain] and take [messages].
class PxsControlHub implements ffi.Finalizable {
  PxsControlHub() : _hub = Pxs.bindings.pxs_control_hub_new() {
    if (_hub == ffi.nullptr) throw PxsException(-5, 'no hub');
    _finalizer.attach(this, _hub.cast(), detach: this);
  }

  static final _finalizer = ffi.NativeFinalizer(Pxs.bindings.addresses.pxs_control_hub_free.cast());

  final ffi.Pointer<pxs_control_hub> _hub;
  bool _disposed = false;

  PxsBindings get _b => Pxs.bindings;

  ffi.Pointer<pxs_control_hub> get _live {
    if (_disposed) throw StateError('the hub was disposed');
    return _hub;
  }

  void _ok(int status, String what) {
    if (status != 0) throw PxsException(status, what);
  }

  /// 4 to 32 letters or digits: it travels in an address.
  static bool pinValid(String pin) => using((arena) => Pxs.bindings.pxs_control_pin_valid(_text(pin, arena)) == 1);

  /// The code asked, "" for none. False when it is not one.
  bool setPin(String pin) => using((arena) => _b.pxs_control_hub_set_pin(_live, _text(pin, arena)) == 0);

  /// The page at /control and its Content-Security-Policy; [frameable]: a page of the same site may frame it.
  void setPage(String html, String policy, {bool frameable = false}) => using((arena) =>
      _ok(_b.pxs_control_hub_set_page(_live, _text(html, arena), _text(policy, arena), frameable ? 1 : 0), 'the controls page'));

  /// The page at /.
  void setFrontPage(String html, String policy) => using(
      (arena) => _ok(_b.pxs_control_hub_set_front_page(_live, _text(html, arena), _text(policy, arena)), 'the front page'));

  /// Those given are changed (pxs_control_hub_set_options).
  void setOptions({
    String? name,
    Map<String, Object?>? sizes,
    bool? inspectorAlways,
    bool? sharedPage,
    int? nameParts,
    int? maxFrame,
    int? maxClients,
    int? pingInterval,
  }) =>
      using((arena) => _ok(
          _b.pxs_control_hub_set_options(
              _live,
              _text(
                  jsonEncode({
                    if (name != null) 'name': name,
                    if (sizes != null) 'sizes': sizes,
                    if (inspectorAlways != null) 'inspector': inspectorAlways ? 'always' : 'onDemand',
                    if (sharedPage != null) 'sharedPage': sharedPage,
                    if (nameParts != null) 'nameParts': nameParts,
                    if (maxFrame != null) 'maxFrame': maxFrame,
                    if (maxClients != null) 'maxClients': maxClients,
                    if (pingInterval != null) 'pingInterval': pingInterval,
                  }),
                  arena)),
          'the options'));

  /// The controls, each as it is saved, plus "reset" (its tile has a reset button) and a "label" for each target. Told to every client.
  void setControls(List<Map<String, dynamic>> controls) =>
      using((arena) => _ok(_b.pxs_control_hub_set_controls(_live, _text(jsonEncode(controls), arena)), 'the controls'));

  /// The numbers of a control now. False: there is no such control.
  bool setNumbers(int id, List<double> numbers) => using((arena) {
        final n = arena<ffi.Double>(numbers.isEmpty ? 1 : numbers.length);
        n.asTypedList(numbers.length).setAll(0, numbers);
        return _b.pxs_control_hub_set_numbers(_live, id, n, numbers.length) == 0;
      });

  bool setText(int id, String text) => using((arena) => _b.pxs_control_hub_set_text(_live, id, _text(text, arena)) == 0);

  /// What the filters of a tile made of its last value [input], for the clients that watch it.
  void setTrace(int id, double input, List<double> stages) => using((arena) {
        final n = arena<ffi.Double>(stages.isEmpty ? 1 : stages.length);
        n.asTypedList(stages.length).setAll(0, stages);
        _ok(_b.pxs_control_hub_set_trace(_live, id, input, n, stages.length), 'the trace');
      });

  void setCurrentPage(int id) => _ok(_b.pxs_control_hub_set_current_page(_live, id), 'the page');

  /// A connection accepted from [peer]: its id, 0 when there is no room (close it).
  int open(String peer, int now) => using((arena) => _b.pxs_control_hub_open(_live, _text(peer, arena), now));

  void receive(int client, Uint8List data, int now) => using((arena) {
        final p = arena<ffi.Uint8>(data.isEmpty ? 1 : data.length);
        p.asTypedList(data.length).setAll(0, data);
        _ok(_b.pxs_control_hub_receive(_live, client, p, data.length, now), 'what came');
      });

  /// The connection is gone.
  void closed(int client) => _ok(_b.pxs_control_hub_closed(_live, client), 'the connection');

  /// The port is closed: every client and wrong code forgotten.
  void reset() => _ok(_b.pxs_control_hub_reset(_live), 'the hub');

  /// Every 50 ms.
  void tick(int now) => _ok(_b.pxs_control_hub_tick(_live, now), 'the tick');

  /// The WebSockets open.
  int get clients => _b.pxs_control_hub_clients(_live);

  /// What to write, in order.
  List<PxsHubOutput> drain() => using((arena) {
        final o = arena<pxs_control_hub_out>();
        final all = <PxsHubOutput>[];
        while (_b.pxs_control_hub_drain(_live, o) == 1) {
          final r = o.ref;
          all.add(PxsHubOutput(r.client, r.size == 0 ? Uint8List(0) : Uint8List.fromList(r.data.asTypedList(r.size)), r.close != 0));
        }
        return all;
      });

  /// What the clients asked since: who, and the message. What is not a JSON object is left out.
  List<(int, Map<String, dynamic>)> messages() => using((arena) {
        final who = arena<ffi.Uint64>();
        final all = <(int, Map<String, dynamic>)>[];
        for (;;) {
          final p = _b.pxs_control_hub_message(_live, who);
          if (p == ffi.nullptr) return all;
          try {
            final o = _json(p);
            if (o is Map<String, dynamic>) all.add((who.value, o));
          } on FormatException {
            continue;
          }
        }
      });

  /// A message of the application's own to one client.
  void send(int client, String json) => using((arena) => _ok(_b.pxs_control_hub_send(_live, client, _text(json, arena)), 'a message'));

  /// This client shows a page of the application's: neither the controls nor the current page are told to it.
  void leaveControls(int client) => _ok(_b.pxs_control_hub_leave_controls(_live, client), 'the client');

  void dispose() {
    if (_disposed) return;
    _disposed = true;
    _finalizer.detach(this);
    _b.pxs_control_hub_free(_hub);
  }
}
