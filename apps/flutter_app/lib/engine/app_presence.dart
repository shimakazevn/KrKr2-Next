import 'dart:async';

/// Brings the engine to where the app is: in front, or away. The last word
/// counts, whatever comes while the engine is still busy with an earlier one.
class AppPresence {
  AppPresence({required this.leave, required this.comeBack});

  /// Both answer whether the engine did it.
  final Future<bool> Function() leave;
  final Future<bool> Function() comeBack;

  bool _wanted = true;
  bool _now = true;
  bool _busy = false;
  bool _ready = false;
  bool _closed = false;

  bool get inFront => _wanted;

  void ask({required bool inFront}) {
    _wanted = inFront;
    unawaited(_settle());
  }

  /// The game runs; before that there is nothing that could be told.
  void ready() {
    _ready = true;
    unawaited(_settle());
  }

  /// Another game, or none any more.
  void reset() {
    _ready = false;
    _now = true;
  }

  void close() => _closed = true;

  Future<void> _settle() async {
    if (_busy) return;
    _busy = true;
    try {
      while (_ready && !_closed && _now != _wanted) {
        final bool to = _wanted;
        if (!await (to ? comeBack() : leave())) return;
        _now = to;
      }
    } finally {
      _busy = false;
    }
  }
}
