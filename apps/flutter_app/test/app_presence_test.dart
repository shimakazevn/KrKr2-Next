import 'dart:async';

import 'package:flutter_app/engine/app_presence.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  test('the last word counts, in every order and with every delay', () async {
    int cases = 0;
    for (int n = 1; n <= 7; n++) {
      for (int words = 0; words < 1 << n; words++) {
        for (int slow = 0; slow < 3; slow++) {
          bool runs = true;
          int busy = 0, twice = 0;
          Future<bool> engine(bool to) async {
            if (runs == to) twice++;
            expect(++busy, 1);
            for (int i = 0; i < slow; i++) {
              await Future<void>.value();
            }
            runs = to;
            busy--;
            return true;
          }

          final presence = AppPresence(
            leave: () => engine(false),
            comeBack: () => engine(true),
          );
          if (n.isEven) presence.ready();
          for (int i = 0; i < n; i++) {
            presence.ask(inFront: words >> i & 1 == 1);
            if (i % 3 == slow) await Future<void>.value();
          }
          presence.ready();
          await Future<void>.delayed(Duration.zero);
          expect(runs, words >> (n - 1) & 1 == 1);
          expect(twice, 0);
          cases++;
        }
      }
    }
    expect(cases, 762);
  });

  test('nothing is told before the game runs, after the end, or for ever', () async {
    int told = 0;
    final presence = AppPresence(
      leave: () async {
        told++;
        return false; // the engine does not want to
      },
      comeBack: () async => true,
    );
    presence.ask(inFront: false);
    await Future<void>.delayed(Duration.zero);
    expect(told, 0);
    presence.ready();
    await Future<void>.delayed(Duration.zero);
    expect(told, 1);
    presence.close();
    presence.ask(inFront: false);
    await Future<void>.delayed(Duration.zero);
    expect(told, 1);
  });
}
