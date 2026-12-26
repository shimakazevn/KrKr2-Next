import 'dart:convert';

import 'engine_bridge.dart';

/// A patch of the user that holds scripts of somebody: used once the user has agreed to that very file.
class UnknownPatch {
  const UnknownPatch({required this.path, required this.sha256});

  final String path;
  final String sha256;
}

/// Why a game cannot be started: `missing`, `not a game`, `damaged`, `folder`, or `engine` when the library does not know the command.
class DesktopGameError implements Exception {
  const DesktopGameError(this.reason);

  final String reason;

  @override
  String toString() => 'DesktopGameError($reason)';
}

/// A game on macOS or Linux, from the folder of the game for Windows or from the data file of the phones. All rules are in the engine
/// (cpp/core/environ/PatchLayers.h, DataFolder.h): the folder of the game is only read, what the game writes goes to [data].
class DesktopGame {
  const DesktopGame({required this.open, required this.data, required this.layers});

  /// For engineOpenGame
  final String open;
  final String data;

  /// The patches that count, the highest first
  final List<String> layers;

  /// Before engineOpenGame. [agree] is asked for each patch that the user has not agreed to yet.
  static Future<DesktopGame> prepare(
    EngineBridge bridge, {
    required String base,
    required String appFolder,
    required bool large,
    required Future<bool> Function(UnknownPatch) agree,
  }) async {
    // The parts of a command are lines: a folder whose name holds the end of one would be read as several of them.
    if (<String>[base, appFolder].any((String p) => p.contains(RegExp(r'[\x00-\x1f]')))) {
      throw const DesktopGameError('folder');
    }
    final Map<String, dynamic> answer = await _ask(
      bridge,
      'desktop',
      <String>[base, appFolder, '1', large ? '1' : '0'],
    );
    final String error = answer['error'] as String? ?? 'engine';
    if (error.isNotEmpty) throw DesktopGameError(error);
    Map<String, dynamic> status = answer['patches'] as Map<String, dynamic>;
    for (final Map<String, dynamic> layer in _layers(status)) {
      final bool unknown =
          layer['there'] == true &&
          layer['agreed'] == false &&
          layer['off'] == false &&
          layer['problem'] == '' &&
          layer['sha256'] != '';
      if (!unknown) continue;
      final UnknownPatch patch = UnknownPatch(
        path: layer['path'] as String,
        sha256: layer['sha256'] as String,
      );
      if (await agree(patch)) {
        status = await _ask(bridge, 'agree', <String>[patch.sha256]);
      }
    }
    await _ask(bridge, 'starting', const <String>[]);
    if (await bridge.engineMountPatches() != 0) {
      throw const DesktopGameError('engine');
    }
    return DesktopGame(
      open: answer['open'] as String,
      data: answer['data'] as String,
      layers: <String>[
        for (final Map<String, dynamic> layer in _layers(status))
          if (layer['active'] == true) layer['kind'] as String,
      ],
    );
  }

  /// The game has come up: a new patch is not watched any longer.
  static Future<void> running(EngineBridge bridge) async {
    await _ask(bridge, 'running', const <String>[]);
  }

  static List<Map<String, dynamic>> _layers(Map<String, dynamic> status) =>
      (status['layers'] as List<dynamic>).cast<Map<String, dynamic>>();

  static Future<Map<String, dynamic>> _ask(
    EngineBridge bridge,
    String command,
    List<String> given,
  ) async {
    final String? answer = await bridge.enginePatches(
      command,
      given.join('\n'),
    );
    if (answer == null) throw const DesktopGameError('engine');
    return jsonDecode(answer) as Map<String, dynamic>;
  }
}
