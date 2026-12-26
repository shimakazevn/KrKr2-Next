import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:path_provider/path_provider.dart';

import '../engine/engine_bridge.dart';
import '../engine/flutter_engine_bridge_adapter.dart';
import '../pages/game_page.dart';
import '../pages/home_page.dart';

/// Lets a test drive the packaged app on a Mac or Linux (tests/desktop/smoke.py), and is not there otherwise: it only wakes up when the app is started with
/// KRKR2_DESKTOP_SMOKE=1. Then it reads a plan with a small made-up game from its standard input, and says on its standard output what happened, one line of
/// JSON at a time after [mark]. Nothing comes from or goes to other files, so it works inside the sandbox of macOS as it is.
///
/// It gives no more rights than a user has at the window. The game is one it has written itself, below the folder for temporary files. Whether a patch is used
/// is asked in the usual dialog, whose button it presses. And what was agreed to is kept in a folder of its own, not in the one of the real games.
class DesktopSmoke {
  static bool get wanted =>
      (Platform.isMacOS || Platform.isLinux) &&
      Platform.environment['KRKR2_DESKTOP_SMOKE'] == '1';

  static const String mark = 'KRKR2-SMOKE ';

  final GlobalKey _all = GlobalKey();
  final Stopwatch _since = Stopwatch()..start();
  final List<String> _logs = <String>[];
  EngineBridge? _engine;

  void run(Widget app) {
    FlutterError.onError = (FlutterErrorDetails e) =>
        _say('error', <String, Object?>{'text': '${e.exception}'});
    runApp(RepaintBoundary(key: _all, child: app));
    unawaited(_guarded());
  }

  void _say(String step, [Map<String, Object?> what = const <String, Object?>{}]) {
    stdout.writeln(
      mark +
          jsonEncode(<String, Object?>{
            'step': step,
            'ms': _since.elapsedMilliseconds,
            ...what,
          }),
    );
  }

  Future<void> _guarded() async {
    bool good = false;
    try {
      final Map<String, dynamic> plan =
          jsonDecode(await stdin.transform(utf8.decoder).join())
              as Map<String, dynamic>;
      await _play(plan).timeout(
        Duration(seconds: plan['seconds'] as int? ?? 60),
      );
      good = true;
    } catch (e, s) {
      _say('failed', <String, Object?>{
        'text': '$e',
        'at': '$s'.split('\n').take(6).toList(),
        'log': _logs.length > 60 ? _logs.sublist(_logs.length - 60) : _logs,
      });
    }
    _say('end', <String, Object?>{'good': good});
    await stdout.flush();
    if (!good) exit(4);
    await ServicesBinding.instance.exitApplication(ui.AppExitType.cancelable);
  }

  Future<void> _until(String what, bool Function() isSo, {int seconds = 30}) async {
    final Stopwatch t = Stopwatch()..start();
    while (!isSo()) {
      if (t.elapsed.inSeconds >= seconds) {
        throw TimeoutException('waited $seconds s for: $what');
      }
      await Future<void>.delayed(const Duration(milliseconds: 50));
    }
  }

  /// Every element for which [test] holds
  List<Element> _find(bool Function(Widget) test) {
    final List<Element> found = <Element>[];
    void look(Element e) {
      if (test(e.widget)) found.add(e);
      e.visitChildren(look);
    }

    _all.currentContext?.visitChildElements(look);
    return found;
  }

  bool _shows<T extends Widget>() => _find((Widget w) => w is T).isNotEmpty;

  Future<void> _play(Map<String, dynamic> plan) async {
    await WidgetsBinding.instance.waitUntilFirstFrameRasterized;
    _say('first frame');
    await _until(
      'the main screen',
      () => _shows<HomePage>() && !_shows<CircularProgressIndicator>(),
    );
    await Future<void>.delayed(const Duration(milliseconds: 500));
    final ui.FlutterView view = View.of(_all.currentContext!);
    _say('main screen', <String, Object?>{
      'title': (_find((Widget w) => w is Title).first.widget as Title).title,
      'texts': <String?>[
        for (final Element e in _find((Widget w) => w is Text))
          (e.widget as Text).data,
      ],
      'view': <double>[view.physicalSize.width, view.physicalSize.height],
      'engine': HomePage.builtInEngine() != null,
      'picture': await _picture(const <String, dynamic>{}),
    });
    await Future<void>.delayed(Duration(seconds: plan['hold'] as int? ?? 0));
    final String? open = plan['open'] as String?;
    if (open != null) await _playGame(plan, open);
  }

  Future<void> _playGame(Map<String, dynamic> plan, String open) async {
    final Directory temp = await (await getTemporaryDirectory())
        .create(recursive: true)
        .then((Directory d) => d.createTemp('krkr2_smoke_'));
    final Directory own = Directory(
      '${(await getApplicationSupportDirectory()).path}/smoke',
    );
    final Directory game = Directory('${temp.path}/まい Game');
    try {
      final Map<String, Uint8List> files = <String, Uint8List>{
        for (final MapEntry<String, dynamic> f
            in (plan['files'] as Map<String, dynamic>).entries)
          f.key: base64Decode(f.value as String),
      };
      await game.create();
      for (final MapEntry<String, Uint8List> f in files.entries) {
        final File file = File('${game.path}/${f.key}');
        await file.parent.create(recursive: true);
        await file.writeAsBytes(f.value);
      }
      final ProcessResult closed = await Process.run('/bin/chmod', <String>['-R', 'a-w', game.path]);
      final Map<String, String> before = await _seen(game);
      _say('game written', <String, Object?>{
        'files': files.length,
        'chmod': closed.exitCode,
        'read only': !await _canWrite(game),
      });

      final NavigatorState navigator =
          (_find((Widget w) => w is Navigator).first as StatefulElement).state
              as NavigatorState;
      unawaited(
        navigator.push(
          MaterialPageRoute<void>(
            builder: (_) => GamePage(
              gamePath: open == '.' ? game.path : '${game.path}/$open',
              ffiLibraryPath: HomePage.builtInEngine(),
              desktopFolder: own.path,
              onLog: _logs.add,
              engineBridgeBuilder: ({String? ffiLibraryPath}) =>
                  _engine = createEngineBridge(ffiLibraryPath: ffiLibraryPath),
            ),
          ),
        ),
      );

      bool failed() => _logs.any((String l) => l.startsWith('ERROR'));
      if (plan['fails'] == true) {
        await _until('the message that it cannot start', failed);
        await Future<void>.delayed(const Duration(milliseconds: 400));
        _say('told that it cannot start', <String, Object?>{
          'error': _logs.firstWhere((String l) => l.startsWith('ERROR')),
          'picture': await _picture(const <String, dynamic>{}),
        });
      } else {
        await _untilPlayed(plan, own, failed);
        _say('played', <String, Object?>{
          'picture': await _picture(plan['colours'] as Map<String, dynamic>),
          'frame': await _frame(plan['colours'] as Map<String, dynamic>),
          'surface': <String>[
            for (final String t in <String>['Texture', 'RawImage'])
              if (_find((Widget w) => '${w.runtimeType}' == t).isNotEmpty) t,
          ],
          'renderer': _engine?.engineGetRendererInfo(),
        });
      }

      navigator.pop();
      await Future<void>.delayed(const Duration(seconds: 1));
      if (_shows<GamePage>()) throw StateError('the page of the game stays');
      final Map<String, String> after = await _seen(game);
      _say('after the game', <String, Object?>{
        'game unchanged':
            before.length == after.length &&
            before.entries.every(
              (MapEntry<String, String> e) => after[e.key] == e.value,
            ),
        'written': <String>[
          if (await own.exists())
            for (final FileSystemEntity f in await own.list(recursive: true).toList())
              if (f is File) f.path.substring(own.path.length + 1),
        ],
        'log': _logs,
      });
    } finally {
      await Process.run('/bin/chmod', <String>['-R', 'u+w', game.path]);
      await temp.delete(recursive: true);
      if (plan['keep'] != true && await own.exists()) {
        await own.delete(recursive: true);
      }
    }
  }

  /// Answers the dialogs that come, until the game has written its result
  Future<void> _untilPlayed(
    Map<String, dynamic> plan,
    Directory own,
    bool Function() failed,
  ) async {
    Future<File?> result() async {
      if (!await own.exists()) return null;
      await for (final FileSystemEntity f in own.list(recursive: true)) {
        if (f is File && f.path.endsWith('/savedata/result.txt')) return f;
      }
      return null;
    }

    final Stopwatch t = Stopwatch()..start();
    while (true) {
      if (failed()) throw StateError('the game did not start');
      if (t.elapsed.inSeconds > 40) throw TimeoutException('the game did not play');
      await Future<void>.delayed(const Duration(milliseconds: 100));
      if (_shows<AlertDialog>()) {
        await _answer(plan['consent'] as String?);
        continue;
      }
      final File? file = await result();
      if (file == null || !_logs.contains('Tick loop started')) continue;
      final Uint8List b = await file.readAsBytes();
      _say('result', <String, Object?>{'bytes': base64Encode(b)});
      await Future<void>.delayed(const Duration(seconds: 1)); // some frames
      return;
    }
  }

  Future<void> _answer(String? consent) async {
    final List<String?> texts = <String?>[
      for (final Element e in _find((Widget w) => w is AlertDialog))
        ...<String?>[
          for (final Widget? w in <Widget?>[
            (e.widget as AlertDialog).title,
            (e.widget as AlertDialog).content,
          ])
            if (w is Text) w.data,
        ],
    ];
    _say('asked', <String, Object?>{
      'texts': texts,
      'mounted before': _logs.any((String l) => l.startsWith('Patches:')),
    });
    if (consent == null) throw StateError('a question that was not expected');
    final Element button = _find(
      (Widget w) => consent == 'yes' ? w is FilledButton : w is TextButton,
    ).last;
    (button.widget as ButtonStyleButton).onPressed!();
    await _until('the dialog to go', () => !_shows<AlertDialog>(), seconds: 5);
    _say('answered', <String, Object?>{'with': consent});
  }

  /// Names, sizes, times and what is in them
  Future<Map<String, String>> _seen(Directory folder) async {
    final Map<String, String> out = <String, String>{};
    await for (final FileSystemEntity f in folder.list(recursive: true)) {
      final FileStat s = await f.stat();
      int sum = 7;
      if (f is File) {
        for (final int b in await f.readAsBytes()) {
          sum = (sum * 31 + b) & 0x3fffffffffff;
        }
      }
      out[f.path] = '${s.type} ${s.size} ${s.modified.microsecondsSinceEpoch} $sum';
    }
    return out;
  }

  Future<bool> _canWrite(Directory folder) async {
    try {
      final File f = File('${folder.path}/try');
      await f.writeAsString('x');
      await f.delete();
      return true;
    } on FileSystemException {
      return false;
    }
  }

  /// What the window shows, as numbers and as a PNG
  Future<Map<String, Object?>> _picture(Map<String, dynamic> colours) async {
    final RenderRepaintBoundary all =
        _all.currentContext!.findRenderObject()! as RenderRepaintBoundary;
    final ui.Image image = await all.toImage();
    try {
      final ByteData rgba = (await image.toByteData())!;
      final ByteData png =
          (await image.toByteData(format: ui.ImageByteFormat.png))!;
      return <String, Object?>{
        ..._measured(rgba.buffer.asUint8List(), image.width, image.height, image.width * 4, colours),
        'png': base64Encode(png.buffer.asUint8List()),
      };
    } finally {
      image.dispose();
    }
  }

  /// The last frame of the engine, when it can be read (not with a surface that is shared with the graphics card)
  Future<Map<String, Object?>?> _frame(Map<String, dynamic> colours) async {
    final EngineFrameData? f = await _engine?.engineReadFrame();
    if (f == null) return null;
    return _measured(f.pixels, f.info.width, f.info.height, f.info.strideBytes, colours);
  }

  /// For each colour which part of the picture has it, and where its middle is (0 to 1 from the left and from the top)
  Map<String, Object?> _measured(Uint8List p, int w, int h, int stride, Map<String, dynamic> colours) {
    final List<MapEntry<String, dynamic>> all = colours.entries.toList();
    final List<int> n = List<int>.filled(all.length, 0);
    final List<int> xs = List<int>.filled(all.length, 0);
    final List<int> ys = List<int>.filled(all.length, 0);
    final Set<int> different = <int>{};
    for (int y = 0; y < h; y += 2) {
      for (int x = 0; x < w; x += 2) {
        final int i = y * stride + x * 4;
        if (different.length < 1000) {
          different.add(p[i] << 16 | p[i + 1] << 8 | p[i + 2]);
        }
        for (int c = 0; c < all.length; c++) {
          final int want = all[c].value as int;
          if ((p[i] - (want >> 16)).abs() > 3 ||
              (p[i + 1] - (want >> 8 & 255)).abs() > 3 ||
              (p[i + 2] - (want & 255)).abs() > 3) {
            continue;
          }
          n[c]++;
          xs[c] += x;
          ys[c] += y;
        }
      }
    }
    final int total = ((w + 1) ~/ 2) * ((h + 1) ~/ 2);
    return <String, Object?>{
      'size': <int>[w, h],
      'different colours': different.length,
      'colours': <String, List<double>>{
        for (int c = 0; c < all.length; c++)
          all[c].key: <double>[
            n[c] / total,
            n[c] == 0 ? -1 : xs[c] / n[c] / w,
            n[c] == 0 ? -1 : ys[c] / n[c] / h,
          ],
      },
    };
  }
}
