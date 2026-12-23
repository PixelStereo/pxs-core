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
    ui.dispose();
  });
}
