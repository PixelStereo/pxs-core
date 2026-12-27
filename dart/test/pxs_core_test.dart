// SPDX-License-Identifier: AGPL-3.0-only OR LicenseRef-PixelStereo-Commercial
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:io' as io;
import 'dart:typed_data';

import 'package:pxs_core/pxs_core.dart';
import 'package:test/test.dart';

String libraryPath() {
  final env = Platform.environment['PXS_C_LIBRARY'];
  if (env != null && env.isNotEmpty) return env;
  final name = Platform.isWindows ? 'pxs_c.dll' : Platform.isMacOS ? 'libpxs_c.dylib' : 'libpxs_c.so';
  return '../build-shared/$name';
}

void main() {
  setUpAll(() => Pxs.open(path: libraryPath()));

  test('the library is the version this package is written for', () {
    expect(Pxs.isOpen, isTrue);
    expect(Pxs.version, matches(RegExp(r'^\d+\.\d+\.\d+$')));
  });

  group('OSC', () {
    test('a message goes round', () {
      final bytes = Osc.encode('/mix/level', 'ifs', [7, 0.5, 'hé']);
      expect(bytes.length % 4, 0);
      final messages = Osc.decode(bytes);
      expect(messages, hasLength(1));
      expect(messages[0].address, '/mix/level');
      expect(messages[0].types, 'ifs');
      expect(messages[0].args, [7, 0.5, 'hé']);
    });

    test('every value kind is carried by its tag', () {
      final bytes = Osc.encode('/k', 'ihfdsbTFN', [1, 2, 0.25, 0.5, 'x', Uint8List.fromList([1, 2, 3]), true, false, null]);
      final args = Osc.decode(bytes).single.args;
      expect(args[0], 1);
      expect(args[1], 2);
      expect(args[2], 0.25);
      expect(args[3], 0.5);
      expect(args[4], 'x');
      expect(args[5], Uint8List.fromList([1, 2, 3]));
      expect(args[6], true);
      expect(args[7], false);
      expect(args[8], isNull);
    });

    test('a hostile packet is an exception, not a crash', () {
      expect(() => Osc.decode(Uint8List.fromList([1, 2, 3])), throwsA(isA<PxsException>().having((e) => e.status, 'status', -2)));
      expect(() => Osc.decode(Uint8List(0)), throwsA(isA<PxsException>()));
      final big = Uint8List(2 << 20)..[0] = 0x2f;
      expect(() => Osc.decode(big), throwsA(isA<PxsException>()));
      // an address, then type tags, that are not UTF-8
      expect(Osc.decode(Uint8List.fromList([0x2f, 0xff, 0x61, 0, 0x2c, 0, 0, 0])).single.address, '/\ufffda');
      expect(Osc.decode(Uint8List.fromList([0x2f, 0x61, 0, 0, 0x2c, 0xff, 0, 0])).single.types, '\ufffd');
    });
  });

  group('the address space', () {
    late PxsTree tree;
    var level = 0.25;
    var on = false;
    var mode = 'a';
    var cue = -1;
    var resets = 0;
    final told = <Uint8List>[];

    setUp(() {
      level = 0.25;
      on = false;
      mode = 'a';
      cue = -1;
      resets = 0;
      told.clear();
      tree = PxsTree();
      tree.onOutput = told.add;
      tree.addParameter('/mix/level', ParameterType.float, label: 'Level', get: () => level, set: (v) => level = (v as num).toDouble());
      tree.addParameter('/mix/on', ParameterType.bool_, get: () => on, set: (v) => on = v as bool);
      tree.addParameter('/osc/mode', ParameterType.choice, choices: ['a', 'b', 'c'], get: () => mode, set: (v) => mode = v as String);
      tree.addParameter('/osc/reset', ParameterType.trigger, set: (_) => resets++);
      tree.addAction('/show/go', 'i', (args) {
        cue = args.single as int;
        return true;
      });
      tree.addSignal('/detect/peak', 'f');
    });

    tearDown(() => tree.dispose());

    test('a tree disposed from the handler that is writing it is freed after the write', () {
      final own = PxsTree();
      own.addParameter('/x', ParameterType.float, get: () => 0.0, set: (_) => own.dispose());
      expect(own.applyPacket(Osc.encode('/x', 'f', [0.5])), 1);
      expect(() => own.applyPacket(Osc.encode('/x', 'f', [0.5])), throwsStateError);
    });

    test('OSC writes a parameter, within its limits', () {
      expect(tree.applyPacket(Osc.encode('/mix/level', 'f', [9.0])), 1);
      expect(level, 1.0);
      expect(tree.applyPacket(Osc.encode('/mix/level', 's', ['loud'])), 0);
      expect(tree.applyPacket(Osc.encode('/mix/on', 'T', [])), 1);
      expect(on, isTrue);
      expect(tree.applyPacket(Osc.encode('/osc/mode', 's', ['B'])), 1);
      expect(mode, 'b');
      expect(tree.applyPacket(Osc.encode('/osc/reset', '', [])), 1);
      expect(resets, 1);
      expect(tree.applyPacket(Osc.encode('/show/go', 'i', [3])), 1);
      expect(cue, 3);
      expect(tree.applyPacket(Osc.encode('/mix/*', 'f', [0.5])), greaterThanOrEqualTo(1));
      expect(() => tree.applyPacket(Uint8List.fromList([1, 2, 3])), throwsA(isA<PxsException>()));
    });

    test('what the tree says comes out as OSC', () {
      level = 0.75;
      expect(tree.changed('/mix/level'), isTrue);
      expect(told, hasLength(1));
      final m = Osc.decode(told.single).single;
      expect(m.address, '/mix/level');
      expect(m.args, [0.75]);
      expect(tree.fire('/detect/peak', [0.9]), isTrue);
      expect(told, hasLength(2));
      expect(tree.fire('/mix/level', [1.0]), isFalse);
      expect(tree.changed('/nowhere'), isFalse);
    });

    test('an OSCQuery client is answered', () {
      final value = tree.oscQueryAnswer('GET', '/mix/level?VALUE');
      expect(value.status, 200);
      expect(jsonDecode(value.body!), {'VALUE': [0.25]});
      final host = tree.oscQueryAnswer('GET', '/?HOST_INFO', name: 'App', oscPort: 9000);
      expect(jsonDecode(host.body!)['OSC_PORT'], 9000);
      expect(tree.oscQueryAnswer('GET', '/nowhere').status, 404);
      expect(tree.oscQueryAnswer('GET', '/nowhere').body, isNull);
      expect(tree.oscQueryAnswer('POST', '/').status, 405);
      final root = jsonDecode(tree.oscQueryAnswer('GET', '/').body!) as Map<String, dynamic>;
      expect((root['CONTENTS'] as Map).keys, containsAll(['mix', 'osc', 'show', 'detect']));
    });

    test('a page of another machine opens no WebSocket', () {
      expect(PxsTree.oscQueryOriginAllowed(null), isTrue);
      expect(PxsTree.oscQueryOriginAllowed('http://127.0.0.1:8080'), isTrue);
      expect(PxsTree.oscQueryOriginAllowed('http://10.0.0.4', ownAddresses: ['10.0.0.3', '10.0.0.4']), isTrue);
      expect(PxsTree.oscQueryOriginAllowed('http://10.0.0.4'), isFalse);
      expect(PxsTree.oscQueryOriginAllowed('https://example.com'), isFalse);
    });

    test('presets and locks', () {
      final preset = tree.presetCapture('Intro');
      expect(jsonDecode(preset)['name'], 'Intro');
      level = 0.1;
      on = false;
      expect(tree.lock('/mix/on', true), isTrue);
      expect(tree.presetRecall(preset), greaterThanOrEqualTo(2));
      expect(level, 0.25);
      expect(on, isFalse); // the locked switch keeps its value
      expect(tree.lock('/nowhere', true), isFalse);
      expect(tree.presetRecall('not json'), 0);
    });

    test('a node can be removed', () {
      expect(tree.remove('/mix/on'), isTrue);
      expect(tree.remove('/mix/on'), isFalse);
      expect(tree.applyPacket(Osc.encode('/mix/on', 'T', [])), 0);
    });

    test('a disposed tree says so', () {
      final other = PxsTree()..dispose();
      other.dispose(); // twice is fine
      expect(() => other.applyPacket(Osc.encode('/a', '', [])), throwsStateError);
    });
  });

  test('a string given by a getter survives until the next read', () {
    final tree = PxsTree();
    var text = 'première';
    tree.addParameter('/t', ParameterType.text, get: () => text, set: (v) => text = v as String);
    expect(jsonDecode(tree.oscQueryAnswer('GET', '/t?VALUE').body!), {'VALUE': ['première']});
    text = 'seconde';
    expect(jsonDecode(tree.oscQueryAnswer('GET', '/t?VALUE').body!), {'VALUE': ['seconde']});
    tree.applyPacket(Osc.encode('/t', 's', ['écrit']));
    expect(text, 'écrit');
    tree.dispose();
  });

  group('a node of several arguments', () {
    test('a point is read and written as a whole, with its range and default, and holds its components', () {
      var x = 0.5, y = 0.25;
      final tree = PxsTree();
      tree.addNode('/pad/xy', 'ff',
          description: 'A point',
          min: [0, 0],
          max: [1, 1],
          defaults: [0.5, 0.5],
          get: () => [x, y],
          set: (v) {
            x = (v[0] as num).toDouble();
            y = (v[1] as num).toDouble();
            return true;
          });
      tree.addNode('/pad/xy/x', 'f', access: 1, get: () => [x]);
      final answer = tree.oscQueryAnswer('GET', '/pad/xy');
      expect(answer.status, 200);
      final node = jsonDecode(answer.body!) as Map<String, dynamic>;
      expect(node['TYPE'], 'ff');
      expect(node['VALUE'], [0.5, 0.25]);
      expect(node['DEFAULT_VALUE'], [0.5, 0.5]);
      expect(node['RANGE'], hasLength(2));
      expect((node['CONTENTS'] as Map).keys, ['x']); // a value that holds a node
      tree.applyPacket(Osc.encode('/pad/xy', 'ff', [0.9, 0.1]));
      expect(x, closeTo(0.9, 1e-6));
      expect(y, closeTo(0.1, 1e-6));
      tree.dispose();
    });

    test('removing a path frees what it called back into, and the namespace can be made again', () {
      final tree = PxsTree();
      for (var round = 0; round < 3; round++) {
        tree.addNode('/dev/a', 'f', get: () => [round.toDouble()], set: (v) => true);
        tree.addAction('/dev/go', 'N', (_) => true);
        expect(jsonDecode(tree.oscQueryAnswer('GET', '/dev/a?VALUE').body!)['VALUE'], [round.toDouble()]);
        expect(tree.remove('/dev'), isTrue);
        expect(tree.oscQueryAnswer('GET', '/dev/a').status, 404);
      }
      tree.dispose();
    });

    test('a text with its keys, and a string that is read back', () {
      var key = 'add';
      final tree = PxsTree();
      tree.addNode('/blend', 's', vals: ['normal', 'add'], get: () => [key], set: (v) {
        key = '${v[0]}';
        return true;
      });
      final node = jsonDecode(tree.oscQueryAnswer('GET', '/blend').body!) as Map<String, dynamic>;
      expect(node['VALUE'], ['add']);
      expect((node['RANGE'] as List).first['VALS'], ['normal', 'add']);
      tree.dispose();
    });
  });

  group('the other side: a device\'s tree', () {
    const device = '{"FULL_PATH":"/","ACCESS":0,"CONTENTS":{"color":{"FULL_PATH":"/color","ACCESS":0,"CONTENTS":{'
        '"tint":{"FULL_PATH":"/color/tint","TYPE":"f","ACCESS":3,"VALUE":[0.25],"DEFAULT_VALUE":[0.0],"RANGE":[{"MIN":-100,"MAX":100}],'
        '"CONTENTS":{"enable":{"FULL_PATH":"/color/tint/enable","TYPE":"T","ACCESS":3,"VALUE":[true]}}}}},'
        '"blend":{"FULL_PATH":"/blend","TYPE":"s","ACCESS":3,"VALUE":["add"],"RANGE":[{"VALS":["normal","add"]}]},'
        '"go":{"FULL_PATH":"/go","TYPE":"N","ACCESS":2}}}';

    test('a value that holds a node is a parameter, and a container only holds', () {
      final tree = PxsRemoteTree();
      expect(tree.load('not json'), isFalse);
      expect(tree.load(device), isTrue);
      final tint = tree.node('/color/tint')!;
      expect(tint.hasValue, isTrue);
      expect(tint.isContainer, isFalse);
      expect(tint.children, ['enable']);
      expect(tint.value, [0.25]);
      expect(tint.param!.type, 'float');
      expect(tint.param!.min, -100);
      expect(tint.param!.defaultValue, [0.0].first);
      expect(tree.node('/color')!.isContainer, isTrue);
      expect(tree.node('/nothing'), isNull);
      tree.dispose();
    });

    test('choices, actions, and no reset without a DEFAULT_VALUE', () {
      final tree = PxsRemoteTree()..load(device);
      final blend = tree.node('/blend')!.param!;
      expect(blend.type, 'choice');
      expect(blend.choices, ['normal', 'add']);
      expect(blend.defaultValue, isNull);
      expect(tree.node('/go')!.kind, 'action');
      expect(tree.node('/go')!.param!.type, 'trigger');
      tree.dispose();
    });

    test('a write is the OSC message the node takes', () {
      final tree = PxsRemoteTree()..load(device);
      String said(Uint8List? packet) => packet == null ? 'refused' : Osc.decode(packet).single.toString();
      expect(said(tree.packetFor('/color/tint', [1])), 'OscMessage(/color/tint, f, [1.0])');
      expect(said(tree.packetFor('/color/tint/enable', [0])), 'OscMessage(/color/tint/enable, F, [false])');
      expect(said(tree.packetFor('/go', [])), 'OscMessage(/go, N, [null])');
      expect(tree.packetFor('/color/tint', [1, 2]), isNull);
      expect(tree.packetFor('/color/tint', [double.nan]), isNull);
      expect(tree.packetFor('/nothing', [1]), isNull);
      expect(said(PxsRemoteTree.packetOf('/a', 'is', [2.6, 'x'])), 'OscMessage(/a, is, [3, x])');
      expect(PxsRemoteTree.packetOf('/a', '', []), isNull);
      tree.dispose();
    });

    test('values are followed, and the signature is of what the tree is made of', () {
      final tree = PxsRemoteTree()..load(device);
      final before = tree.signature();
      expect(tree.setValue('/color/tint', [0.75]), isTrue);
      expect(tree.node('/color/tint')!.value, [0.75]);
      expect(tree.setValue('/nothing', [1]), isFalse);
      expect(tree.signature(), before);
      expect(tree.leaves(), ['/blend', '/color/tint', '/color/tint/enable', '/go']);
      tree.clear();
      expect(tree.leaves(), isEmpty);
      expect(tree.node('/blend'), isNull);
      tree.dispose();
    });
  });

  group('DMX', () {
    test('an sACN frame goes round', () {
      final frame = DmxFrame(sacn: true, universe: 7, priority: 100, sequence: 9, name: 'Pixel Stereo', values: Uint8List.fromList(List.generate(512, (i) => i & 255)));
      final packet = Dmx.encode(frame);
      expect(packet.length, 638);
      final back = Dmx.decode(packet, sacn: true);
      expect(back.universe, 7);
      expect(back.priority, 100);
      expect(back.sequence, 9);
      expect(back.name, 'Pixel Stereo');
      expect(back.values[300], 300 & 255);
      expect(() => Dmx.decode(packet, sacn: false), throwsA(isA<PxsException>()));
      final long = DmxFrame(sacn: true, universe: 7, name: '${'a' * 62}\u00e9'); // 63 bytes at most, no half character
      expect(Dmx.decode(Dmx.encode(long), sacn: true).name, 'a' * 62);
    });

    test('an Art-Net frame, and what is out of range', () {
      final packet = Dmx.encode(DmxFrame(universe: 5, length: 10, values: Uint8List.fromList([1, 2, 3])));
      expect(packet.length, 28);
      final back = Dmx.decode(packet, sacn: false);
      expect(back.universe, 5);
      expect(back.length, 10);
      expect(back.values.sublist(0, 3), [1, 2, 3]);
      expect(() => Dmx.encode(DmxFrame(sacn: true, universe: 0)), throwsA(isA<PxsException>()));
    });
  });

  group('MIDI', () {
    test('built is read back', () {
      final cc = Midi.controlChange(3, 7, 1.0);
      expect(cc, [0xB2, 7, 127]);
      final m = Midi.parse(cc)!;
      expect(m.kind, MidiKind.controlChange);
      expect(m.channel, 3);
      expect(m.number, 7);
      expect(m.value, 1.0);
      expect(Midi.parse(Midi.noteOff(1, 60))!.value, 0.0);
      expect(Midi.parse(Midi.pitchBend(2, 0.5))!.kind, MidiKind.pitchBend);
      expect(Midi.parse(Midi.programChange(1, 12))!.number, 12);
      expect(Midi.parse(Uint8List.fromList([0xF8])), isNull); // a clock is not read
    });
  });

  group('interactions', () {
    test('a track drives two devices through shared filters, an Action, all or nothing', () {
      final host = _Stage();
      final interactions = PxsInteractions(host);
      addTearDown(interactions.dispose);
      final id = interactions.set(jsonEncode({
        'source': 'internal',
        'source_param': 'timelines/main/tracks/dimmer/output',
        'shared_filters': [
          {'type': 'math', 'op': 'multiply', 'a': 2},
        ],
      }));
      interactions.setGraph(jsonEncode({
        'version': 1,
        'nodes': [
          {'id': '10', 'kind': 0, 'mapping': '$id', 'settings': {'source': 'internal', 'source_param': 'shared'}},
          {'id': '11', 'kind': 2, 'settings': {'layer': '1', 'param': 'a'}},
          {'id': '12', 'kind': 2, 'settings': {'layer': '2', 'param': 'b', 'filters': [{'type': 'math', 'op': 'multiply', 'a': 3}]}},
        ],
        'edges': [
          {'from': '10', 'to': '11'},
          {'from': '10', 'to': '12'},
        ],
      }));
      interactions.step(1 / 60);
      expect(host.values[(1, 'a')], closeTo(0.5, 1e-9));
      expect(host.values[(2, 'b')], closeTo(1.5, 1e-9));
      expect(interactions.output(id, shared: true), closeTo(0.5, 1e-9));

      // A key fires an action twice for two presses in a frame; an Action sets a choice by its key and sends OSC
      interactions.set(jsonEncode({'source': 'keyboard', 'key': 'Space', 'layer': '3', 'param': 'go'}));
      for (final v in [1.0, 0.0, 1.0, 0.0]) {
        interactions.feed(InteractionEvent(InteractionSource.keyboard, address: 'Space', value: v));
      }
      interactions.set(jsonEncode({
        'source': 'internal',
        'source_param': 'timelines/main/tracks/dimmer/output',
        'mode': 'action',
        'conditions': [
          {'op': 'ge', 'a': 0.6},
        ],
        'if_true': [
          {'layer': '3', 'param': 'mode', 'value': 2},
          {'osc_destination': '10.0.0.2:9000', 'osc_address': '/cue', 'osc_arguments': [r'$value', 1]},
        ],
      }));
      host.track = 0.7;
      interactions.step(1 / 60);
      expect(host.fires, 2);
      expect(host.mode, 'fast');
      expect(host.osc, [r'10.0.0.2:9000 /cue ["$value",1]']);
      expect(host.answers, [true]);
      expect(interactions.levels().map((l) => l['id']), contains(id));

      final saved = interactions.save();
      expect(() => interactions.load('{"interaction_graph": {"version": 2}}'), throwsA(isA<PxsException>()));
      expect(interactions.save(), saved);

      interactions.setLearning(true);
      expect(interactions.wantsMidi, isTrue);
      interactions.feed(InteractionEvent(InteractionSource.midi, channel: 1, number: 7, value: 0.5));
      expect(interactions.takeLearned(0.5), isEmpty);
      interactions.step(0.6);
      expect(interactions.takeLearned(0.5).single['number'], 7);
      expect(interactions.remove(999), isFalse);
    });
  });

  group('the application changes the runner from the host\'s own call', () {
    PxsInteractions make(_Stage host) {
      final interactions = PxsInteractions(host);
      interactions.set(jsonEncode({
        'source': 'internal',
        'source_param': 'timelines/main/tracks/dimmer/output',
        'layer': '1',
        'param': 'a',
      }));
      return interactions;
    }

    test('what it asks is answered at once and made when the step is over', () {
      final host = _Stage();
      final interactions = make(host);
      addTearDown(interactions.dispose);
      var removed = false;
      Object? loadError;
      host.onWrite = () {
        host.onWrite = null;
        removed = interactions.remove(1); // known: accepted, made after the step
        try {
          interactions.load('{');
        } on PxsException catch (e) {
          loadError = e; // not a document: refused now
        }
      };
      interactions.step(1 / 60);
      expect(host.values[(1, 'a')], closeTo(0.25, 1e-9));
      expect(removed, isTrue);
      expect(loadError, isA<PxsException>().having((e) => e.status, 'status', -2));
      expect(interactions.remove(1), isFalse); // the step is over: it was made
    });

    test('a dispose asked there waits for the step to return', () {
      final host = _Stage();
      final interactions = make(host);
      host.onWrite = interactions.dispose; // freed from inside the call that is writing: it must not be freed under it
      interactions.step(1 / 60);
      expect(host.values[(1, 'a')], closeTo(0.25, 1e-9));
      expect(() => interactions.step(1 / 60), throwsStateError); // and it is disposed, once it returned
    });
  });

  group('the controls page', () {
    test('a control is read, edited, and put back in a group that is', () {
      final c = PxsControls.read({'id': '4', 'kind': 'slider', 'min': 5, 'max': 1, 'other': 1});
      expect((c['min'], c['max']), (5, 6));
      expect(c.containsKey('other'), isFalse);
      expect(PxsControls.edit(c, {'name': 'Fog', 'curve': 99}), containsPair('curve', 10));
      expect(PxsControls.tidy([{'id': '1', 'kind': 'slider', 'group': '9'}]).single.containsKey('group'), isFalse);
      expect(PxsControls.filterCatalog()['filters'], hasLength(PxsFilters.count));
      expect(const PxsPhysics(mode: PxsPhysics.massSpring).homing().tension, greaterThan(0));
    });

    test('a browser is served, told the values, and what it asks comes to the application', () async {
      final hub = PxsControlHub();
      expect(PxsControlHub.pinValid('no'), isFalse);
      expect(hub.setPin('no'), isFalse);
      hub.setFrontPage('<p>front</p>', "default-src 'none'");
      hub.setPage('<p>controls</p>', "default-src 'none'", frameable: true);
      hub.setOptions(name: 'Desk', maxFrame: 1 << 20, maxClients: 4, pingInterval: 5000, sharedPage: true);
      expect(() => hub.setControls([{'id': '1'}, {'id': '1'}]), throwsA(isA<PxsException>()));
      hub.setControls([{'id': '1', 'kind': 'slider', 'reset': true}, {'id': '2', 'kind': 'text'}]);
      expect(hub.setNumbers(1, [0.5]), isTrue);
      expect(hub.setNumbers(9, [0.5]), isFalse);

      // the transport: what a server on a port does
      final server = await ServerSocket.bind(InternetAddress.loopbackIPv4, 0);
      final sockets = <int, Socket>{};
      final asked = <Map<String, dynamic>>[];
      void pump() {
        asked.addAll([for (final (_, m) in hub.messages()) m]);
        for (final o in hub.drain()) {
          sockets[o.client]?.add(o.bytes);
          if (o.close) {
            hub.closed(o.client);
            sockets.remove(o.client)?.close();
          }
        }
      }

      server.listen((s) {
        final id = hub.open(s.remoteAddress.address, 0);
        sockets[id] = s;
        s.listen((data) {
          hub.receive(id, data, 0);
          pump();
        }, onDone: () {
          hub.closed(id);
          sockets.remove(id);
        });
      });
      final http = HttpClient();
      final page = await (await http.get('127.0.0.1', server.port, '/')).close();
      expect(await utf8.decodeStream(page), '<p>front</p>');
      final ws = await io.WebSocket.connect('ws://127.0.0.1:${server.port}/ws');
      final told = StreamIterator(ws.map((m) => jsonDecode(m as String) as Map<String, dynamic>));
      Future<Map<String, dynamic>> next() async {
        expect(await told.moveNext(), isTrue);
        return told.current;
      }

      final first = await next();
      expect(first['title'], 'Desk');
      expect((first['list'] as List).first, allOf(containsPair('value', 0.5), containsPair('reset', true)));
      ws.add(jsonEncode({'t': 'watch', 'id': '1'}));
      ws.add(jsonEncode({'t': 'load', 'doc': 'é' * 100000})); // longer than one read
      while (asked.length < 2) {
        await Future<void>.delayed(const Duration(milliseconds: 5));
      }
      expect(asked.last['doc'], hasLength(100000));
      hub.setNumbers(1, [0.75]);
      hub.setText(2, 'Hé');
      hub.setTrace(1, 0.75, [0.25]);
      hub.tick(50);
      pump();
      expect((await next())['v'], {'1': 0.75, '2': 'Hé'});
      expect(await next(), containsPair('v', [0.25]));
      hub.setCurrentPage(7);
      pump();
      expect(await next(), {'t': 'page', 'id': '7'});
      hub.leaveControls(sockets.keys.single);
      hub.setControls([]);
      hub.tick(100);
      hub.send(sockets.keys.single, '{"t":"own"}');
      pump();
      expect((await next())['t'], 'own');
      expect(hub.clients, 1);
      await ws.close();
      http.close(force: true);
      await server.close();
      hub.reset();
      hub.dispose();
      hub.dispose();
      expect(() => hub.clients, throwsStateError);
    });
  });

  test('the WebSocket handshake of RFC 6455', () {
    expect(WebSocket.acceptKey('dGhlIHNhbXBsZSBub25jZQ=='), 's3pPLMBiTxaQ9kYGzzhZRbK+xOo=');
  });

  for (final how in ['an OSCQuery answer', 'a capture']) {
    test('a tree disposed from a getter during $how is freed once it is over', () {
      final tree = PxsTree();
      tree.addParameter('/a', ParameterType.float, set: (_) {}, get: () {
        tree.dispose();
        return 0.5;
      });
      tree.addParameter('/b', ParameterType.float, set: (_) {}, get: () => 0.25);
      final said = how == 'a capture' ? tree.presetCapture('p') : tree.oscQueryAnswer('GET', '/').body!;
      expect(said, contains('0.25'));
      expect(() => tree.changed('/b'), throwsStateError);
    });
  }

  test('a text read, removed and added again is the new one', () {
    final tree = PxsTree();
    addTearDown(tree.dispose);
    for (final text in ['one', 'two']) {
      tree.addParameter('/t', ParameterType.text, get: () => text, set: (_) {});
      expect(tree.oscQueryAnswer('GET', '/t?VALUE').body, contains(text));
      expect(tree.oscQueryAnswer('GET', '/t?VALUE').body, contains(text));
      expect(tree.remove('/t'), isTrue);
    }
  });
}

class _Stage extends InteractionHost {
  double track = 0.25;
  final Map<(int, String), double> values = {(1, 'a'): 0, (2, 'b'): 0};
  int fires = 0;
  String mode = '';
  final List<String> osc = [];
  final List<bool> answers = [];
  void Function()? onWrite; // called from inside write, as an application's own code may be

  @override
  InteractionInfo? info(int holder, String path) {
    if (holder == 0 && path == 'timelines/main/tracks/dimmer/output') return const InteractionInfo(ParameterType.float);
    if (values.containsKey((holder, path))) return const InteractionInfo(ParameterType.float, max: 10, step: 0.001);
    if (holder == 3 && path == 'go') return const InteractionInfo(ParameterType.trigger);
    if (holder == 3 && path == 'mode') return const InteractionInfo(ParameterType.choice, choices: ['off', 'slow', 'fast']);
    return null;
  }

  @override
  double? read(int holder, String path) {
    if (holder == 0 && path == 'timelines/main/tracks/dimmer/output') return track;
    if (holder == 3) return 0;
    return values[(holder, path)];
  }

  @override
  bool write(int holder, String path, Object? value) {
    if (values.containsKey((holder, path)) && value is double) {
      values[(holder, path)] = value;
      onWrite?.call();
      return true;
    }
    if (holder == 3 && path == 'go' && value == null) {
      fires++;
      return true;
    }
    if (holder == 3 && path == 'mode' && value is String) {
      mode = value;
      return true;
    }
    return false;
  }

  @override
  void sendOsc(String destination, String address, String argumentsJson, double sourceValue) =>
      osc.add('$destination $address $argumentsJson');

  @override
  void fired(int interaction, bool met) => answers.add(met);
}
