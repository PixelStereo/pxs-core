// SPDX-License-Identifier: AGPL-3.0-only OR LicenseRef-PixelStereo-Commercial
import 'dart:io';

import 'package:pxs_core/pxs_core.dart';
import 'package:test/test.dart';

void main() {
  setUpAll(() => Pxs.open(path: Platform.environment['PXS_C_LIBRARY']));

  test('a gesture on a knob is queued as edits and changes its value', () {
    final ui = PxsUi();
    final knob = ui.add(PxsUiKind.knob, label: 'Position');
    ui.setBounds(knob, 0, 0, 90, 130);
    ui.setValues(knob, [0.5]);
    expect(ui.takeEvents(), isEmpty);
    final first = ui.paint();
    expect(first[knob]!.any((c) => c.text == 'Position'), isTrue);
    expect(ui.paint(), isEmpty);

    expect(ui.down(45, 40, 0), isTrue);
    ui.move(45, 10);
    ui.up(45, 10, 1);
    final edits = [
      for (final e in ui.takeEvents())
        if (e.kind == PxsUiEventKind.edit) PxsUiEdit.values[e.value],
    ];
    expect(edits.first, PxsUiEdit.begin);
    expect(edits.last, PxsUiEdit.end);
    expect(ui.values(knob).first, greaterThan(0.5));
    expect(ui.paint().keys, [knob]);

    // a right click puts it back to its default
    expect(ui.secondary(45, 40), isTrue);
    expect(ui.values(knob).first, 0);
    expect(ui.secondary(95, 40), isFalse);

    ui.remove(knob);
    expect(() => ui.values(knob), throwsA(isA<PxsException>()));
    ui.dispose();
    expect(() => ui.paint(), throwsStateError);
  });

  test('choices, text and points', () {
    final ui = PxsUi();
    final menu = ui.add(PxsUiKind.choiceMenu);
    ui.setChoices(menu, ['Time', 'Ratio']);
    expect(ui.choose(menu, 1), isTrue);
    expect(ui.values(menu), [1]);
    final box = ui.add(PxsUiKind.textBox);
    ui.setText(box, 'héllo');
    expect(ui.text(box), 'héllo');
    final pad = ui.add(PxsUiKind.pointsPad);
    ui.setValues(pad, [0.1, 0.2, 0.8, 0.9]);
    expect(ui.values(pad), [0.1, 0.2, 0.8, 0.9]);
    ui.setBounds(pad, 0, 0, 200, 200);
    bool red() => ui.paint(all: true)[pad]!.any((c) => c.colorFrom == 0xFFFF0000);
    expect(red(), isFalse);
    ui.setBallColor(pad, 1, 0xFFFF0000);
    expect(red(), isTrue);
    ui.setBallColor(pad, 1, 0);
    expect(red(), isFalse);
    expect(() => ui.setBallColor(pad, 2, 0xFFFF0000), throwsA(isA<PxsException>()));
    ui.dispose();
  });

  test('every kind and option of the header has its name here', () {
    final ui = PxsUi();
    addTearDown(ui.dispose);
    final ids = {for (final kind in PxsUiKind.values) kind: ui.add(kind)};
    var y = 0.0;
    for (final id in ids.values) {
      ui.setBounds(id, 0, y += 200, 240, 160);
    }
    expect(ui.paint().length, PxsUiKind.values.length);
    ui.setValues(ids[PxsUiKind.rangeSlider]!, [0.8, 0.2]);
    expect(ui.values(ids[PxsUiKind.rangeSlider]!), [0.2, 0.8]);
    ui.setOption(ids[PxsUiKind.stepGrid]!, PxsUiOption.rows, 2);
    ui.setOption(ids[PxsUiKind.stepGrid]!, PxsUiOption.columns, 8);
    expect(ui.values(ids[PxsUiKind.stepGrid]!).length, 16);
    ui.setOption(ids[PxsUiKind.rangeSlider]!, PxsUiOption.minSpan, 0.1);
    expect(ui.chooseColor(ids[PxsUiKind.gradient]!, 1, 0, 0), isTrue);
    expect(ui.color(ids[PxsUiKind.gradient]!), [1, 0, 0]);
  });
}
