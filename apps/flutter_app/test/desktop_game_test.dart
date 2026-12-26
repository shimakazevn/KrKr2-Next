import 'dart:convert';

import 'package:flutter_app/engine/desktop_game.dart';
import 'package:flutter_app/engine/engine_bridge.dart';
import 'package:flutter_test/flutter_test.dart';

Map<String, dynamic> layer(String kind, {bool there = true, bool agreed = true, bool off = false, String problem = ''}) => <String, dynamic>{
  'kind': kind,
  'there': there,
  'path': '/g/$kind',
  'sha256': kind == 'base' ? '' : 'sum-$kind',
  'problem': problem,
  'off': off,
  'agreed': agreed,
  'active': there && agreed && !off && problem.isEmpty,
};

/// Answers as the engine does
class FakeEngine implements EngineBridge {
  FakeEngine(this.layers, {this.error = '', this.mounts = 0, this.known = true});

  final List<Map<String, dynamic>> layers;
  final String error;
  final int mounts;
  final bool known;
  final List<String> asked = <String>[];

  @override
  Future<String?> enginePatches(String command, String argument) async {
    asked.add('$command:${argument.replaceAll('\n', '|')}');
    if (!known) return null;
    for (final Map<String, dynamic> l in layers) {
      if (command == 'agree' && l['sha256'] == argument) {
        l['agreed'] = true;
        l['active'] = true;
      }
    }
    final Map<String, dynamic> status = <String, dynamic>{'layers': layers};
    if (command != 'desktop') return jsonEncode(status);
    return jsonEncode(<String, dynamic>{'error': error, 'open': '/g/data.xp3', 'data': '/app/games/1', 'patches': error.isEmpty ? status : null});
  }

  @override
  Future<int> engineMountPatches() async {
    asked.add('mount');
    return mounts;
  }

  @override
  dynamic noSuchMethod(Invocation invocation) => super.noSuchMethod(invocation);
}

void main() {
  Future<DesktopGame> start(FakeEngine engine, {bool large = true, bool yes = true, List<String>? questions}) => DesktopGame.prepare(
    engine,
    base: '/g',
    appFolder: '/app',
    large: large,
    agree: (UnknownPatch p) async {
      questions?.add(p.path);
      return yes;
    },
  );

  test('asks for the game, then mounts, and opens what the engine says', () async {
    final FakeEngine engine = FakeEngine(<Map<String, dynamic>>[layer('emote4k'), layer('base')]);
    final DesktopGame game = await start(engine);
    expect(engine.asked, <String>['desktop:/g|/app|1|1', 'starting:', 'mount']);
    expect(<Object>[game.open, game.data, game.layers], <Object>['/g/data.xp3', '/app/games/1', <String>['emote4k', 'base']]);
  });

  test('a folder whose name holds the end of a line is not started from', () async {
    final FakeEngine engine = FakeEngine(<Map<String, dynamic>>[layer('base')]);
    for (final String bad in <String>['/g\n/evil', '/g\r', '/g\u0000']) {
      await expectLater(
        DesktopGame.prepare(engine, base: bad, appFolder: '/app', large: true, agree: (UnknownPatch _) async => true),
        throwsA(isA<DesktopGameError>().having((DesktopGameError e) => e.reason, 'reason', 'folder')),
      );
    }
    expect(engine.asked, isEmpty);
  });

  test('the switch for the 4K patch goes to the engine', () async {
    final FakeEngine engine = FakeEngine(<Map<String, dynamic>>[layer('base')]);
    await start(engine, large: false);
    expect(engine.asked.first, 'desktop:/g|/app|1|0');
  });

  test('a patch of the user is asked for once and only used after a yes', () async {
    for (final bool yes in <bool>[true, false]) {
      final List<String> questions = <String>[];
      final FakeEngine engine = FakeEngine(<Map<String, dynamic>>[layer('xp3', agreed: false), layer('patch3'), layer('base')]);
      final DesktopGame game = await start(engine, yes: yes, questions: questions);
      expect(questions, <String>['/g/xp3']);
      expect(engine.asked.contains('agree:sum-xp3'), yes);
      expect(game.layers, yes ? <String>['xp3', 'patch3', 'base'] : <String>['patch3', 'base']);
    }
  });

  test('one that is off, damaged or not there is not asked for', () async {
    final List<String> questions = <String>[];
    await start(
      FakeEngine(<Map<String, dynamic>>[layer('xp3', agreed: false, off: true), layer('dat', agreed: false, problem: 'damaged'), layer('patch3', agreed: false, there: false)]),
      questions: questions,
    );
    expect(questions, isEmpty);
  });

  test('what goes wrong is told and nothing is mounted', () async {
    for (final (FakeEngine engine, String reason) in <(FakeEngine, String)>[
      (FakeEngine(<Map<String, dynamic>>[], error: 'folder'), 'folder'),
      (FakeEngine(<Map<String, dynamic>>[], known: false), 'engine'),
    ]) {
      await expectLater(start(engine), throwsA(isA<DesktopGameError>().having((DesktopGameError e) => e.reason, 'reason', reason)));
      expect(engine.asked.contains('mount'), isFalse);
    }
    await expectLater(start(FakeEngine(<Map<String, dynamic>>[layer('base')], mounts: -2)), throwsA(isA<DesktopGameError>()));
  });
}
