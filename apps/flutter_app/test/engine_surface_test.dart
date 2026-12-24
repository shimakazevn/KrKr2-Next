import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter_app/engine/engine_bridge.dart';
import 'package:flutter_app/widgets/engine_surface.dart';
import 'package:flutter_test/flutter_test.dart';

/// Counts what is made and given back, and answers only when the test says so.
class FakeBridge implements EngineBridge {
  FakeBridge([this.name = 'a']);

  final String name;
  final List<String> calls = [];
  final Set<int> alive = {};
  static int _next = 1;

  /// While set, what makes or resizes a texture waits for it.
  Completer<void>? gate;
  int engineWidth = 0, engineHeight = 0;
  int textureWidth = 0, textureHeight = 0;
  int busy = 0, mostBusy = 0;

  /// Of the engine: the IOSurface that it draws to, 0 for none.
  int drawsTo = 0;

  Future<T> _work<T>(T Function() what) async {
    busy++;
    if (busy > mostBusy) mostBusy = busy;
    await gate?.future;
    busy--;
    return what();
  }

  Map<String, dynamic> _made(int width, int height) {
    final int id = _next++;
    alive.add(id);
    textureWidth = width;
    textureHeight = height;
    return {'textureId': id, 'ioSurfaceID': id * 10};
  }

  @override
  Future<int> engineSetSurfaceSize({
    required int width,
    required int height,
  }) async {
    calls.add('size');
    engineWidth = width;
    engineHeight = height;
    return 0;
  }

  @override
  Future<Map<String, dynamic>?> createSurfaceTexture({
    required int width,
    required int height,
  }) {
    calls.add('create');
    return _work(() => _made(width, height));
  }

  @override
  Future<Map<String, dynamic>?> createIOSurfaceTexture({
    required int width,
    required int height,
  }) {
    calls.add('create');
    return _work(() => _made(width, height));
  }

  Map<String, dynamic>? _resized(int id, int width, int height) {
    if (!alive.contains(id)) return null;
    textureWidth = width;
    textureHeight = height;
    return {'textureId': id, 'ioSurfaceID': id * 10 + 1};
  }

  @override
  Future<Map<String, dynamic>?> resizeSurfaceTexture({
    required int textureId,
    required int width,
    required int height,
  }) {
    calls.add('resize');
    return _work(() => _resized(textureId, width, height));
  }

  @override
  Future<Map<String, dynamic>?> resizeIOSurfaceTexture({
    required int textureId,
    required int width,
    required int height,
  }) {
    calls.add('resize');
    return _work(() => _resized(textureId, width, height));
  }

  void _gone(int id) {
    calls.add(alive.remove(id) ? 'dispose' : 'dispose of a stranger');
  }

  @override
  Future<void> disposeSurfaceTexture({required int textureId}) async =>
      _gone(textureId);
  @override
  Future<void> disposeIOSurfaceTexture({required int textureId}) async =>
      _gone(textureId);
  @override
  Future<void> disposeTexture({required int textureId}) async =>
      _gone(textureId);

  @override
  Future<int> engineSetRenderTargetIOSurface({
    required int iosurfaceId,
    required int width,
    required int height,
  }) async {
    drawsTo = iosurfaceId;
    return 0;
  }

  @override
  Future<bool> engineGetFrameRenderedFlag() async => false;
  @override
  Future<EngineFrameData?> engineReadFrame() async => null;
  @override
  String engineGetLastError() => '';

  @override
  dynamic noSuchMethod(Invocation invocation) => super.noSuchMethod(invocation);
}

Widget surface(EngineBridge bridge, {double width = 300, double height = 200, Key? key}) =>
    Directionality(
      textDirection: TextDirection.ltr,
      child: MediaQuery(
        data: const MediaQueryData(devicePixelRatio: 1),
        child: Align(
          child: SizedBox(
            width: width,
            height: height,
            child: EngineSurface(
              key: key,
              bridge: bridge,
              active: true,
              externalTickDriven: true,
            ),
          ),
        ),
      ),
    );

void main() {
  for (final platform in [TargetPlatform.android, TargetPlatform.macOS]) {
    final String on = platform.name;

    Future<void> open(WidgetTester tester, Future<void> Function() body) async {
      debugDefaultTargetPlatformOverride = platform;
      try {
        await body();
        await tester.pumpWidget(const SizedBox());
        await tester.pump();
      } finally {
        debugDefaultTargetPlatformOverride = null;
      }
    }

    testWidgets('$on: a texture that comes after the end is given back', (
      tester,
    ) => open(tester, () async {
      final bridge = FakeBridge()..gate = Completer<void>();
      await tester.pumpWidget(surface(bridge));
      await tester.pump();
      expect(bridge.calls, contains('create'));
      await tester.pumpWidget(const SizedBox());
      bridge.gate!.complete();
      await tester.pumpAndSettle();
      expect(bridge.alive, isEmpty);
      expect(bridge.drawsTo, 0);
    }));

    testWidgets('$on: a storm of sizes ends with the last one', (
      tester,
    ) => open(tester, () async {
      final bridge = FakeBridge();
      await tester.pumpWidget(surface(bridge));
      await tester.pumpAndSettle();
      bridge.calls.clear();
      bridge.gate = Completer<void>();
      for (int i = 0; i < 100; i++) {
        await tester.pumpWidget(surface(bridge, width: 301.0 + i, height: 101.0 + i));
      }
      bridge.gate!.complete();
      bridge.gate = null;
      await tester.pumpAndSettle();
      expect([bridge.engineWidth, bridge.engineHeight], [400, 200]);
      expect([bridge.textureWidth, bridge.textureHeight], [400, 200]);
      expect(bridge.calls.length, lessThan(10));
      expect(bridge.alive.length, 1);
    }));

    testWidgets('$on: another engine gets its own texture', (
      tester,
    ) => open(tester, () async {
      final a = FakeBridge('a')..gate = Completer<void>();
      final b = FakeBridge('b');
      await tester.pumpWidget(surface(a));
      await tester.pump();
      await tester.pumpWidget(surface(b));
      await tester.pump();
      a.gate!.complete();
      await tester.pumpAndSettle();
      expect(a.alive, isEmpty);
      expect(b.alive.length, 1);
      expect([...a.calls, ...b.calls], isNot(contains('dispose of a stranger')));
      expect(tester.widget<Texture>(find.byType(Texture)).textureId, b.alive.single);
    }));

    testWidgets('$on: the page after keeps its picture', (
      tester,
    ) => open(tester, () async {
      final bridge = FakeBridge();
      await tester.pumpWidget(surface(bridge, key: const ValueKey(1)));
      await tester.pumpAndSettle();
      await tester.pumpWidget(surface(bridge, key: const ValueKey(2)));
      await tester.pumpAndSettle();
      expect(bridge.alive.length, 1);
      expect(bridge.mostBusy, 1);
      if (platform == TargetPlatform.macOS) {
        expect(bridge.drawsTo, bridge.alive.single * 10);
      }
    }));
  }
}
