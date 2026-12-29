import 'dart:async';
import 'dart:ui' as ui;

import 'package:flutter/foundation.dart';
import 'package:flutter/gestures.dart';
import 'package:flutter/material.dart';
import 'package:flutter/scheduler.dart';
import 'package:flutter/services.dart';

import '../engine/engine_bridge.dart';

class EngineInputEventType {
  static const int pointerDown = 1;
  static const int pointerMove = 2;
  static const int pointerUp = 3;
  static const int pointerScroll = 4;
  static const int keyDown = 5;
  static const int keyUp = 6;
  static const int textInput = 7;
  static const int back = 8;
}

/// Rendering mode for the engine surface.
enum EngineSurfaceMode {
  /// GPU zero-copy mode (macOS: IOSurface, Android: SurfaceTexture).
  gpuZeroCopy,

  /// Flutter Texture with RGBA pixel upload (cross-platform, slower).
  texture,

  /// Pure software decoding via RawImage (slowest, always works).
  software,
}

enum _TargetKind { ioSurface, surfaceTexture, pixels }

/// A texture of Flutter that the engine shows its picture in. It knows the
/// bridge that made it: only that one can take it back.
class _RenderTarget {
  const _RenderTarget(this.kind, this.bridge, this.textureId);

  final _TargetKind kind;
  final EngineBridge bridge;
  final int textureId;

  /// The engine draws into it by itself, no pixels go through Dart.
  bool get zeroCopy => kind != _TargetKind.pixels;

  Future<void> dispose() async {
    switch (kind) {
      case _TargetKind.ioSurface:
        try {
          await bridge.engineSetRenderTargetIOSurface(
            iosurfaceId: 0,
            width: 0,
            height: 0,
          );
        } catch (_) {} // the engine is gone already
        await bridge.disposeIOSurfaceTexture(textureId: textureId);
      case _TargetKind.surfaceTexture:
        await bridge.disposeSurfaceTexture(textureId: textureId);
      case _TargetKind.pixels:
        await bridge.disposeTexture(textureId: textureId);
    }
  }
}

class EngineSurface extends StatefulWidget {
  const EngineSurface({
    super.key,
    required this.bridge,
    required this.active,
    this.surfaceMode = EngineSurfaceMode.gpuZeroCopy,
    this.externalTickDriven = false,
    this.onLog,
    this.onError,
  });

  final EngineBridge bridge;
  final bool active;
  final EngineSurfaceMode surfaceMode;

  /// When true, the internal frame polling timer is disabled.
  /// The parent widget must call [EngineSurfaceState.pollFrame()] after each
  /// engine tick to eliminate the dual-timer phase mismatch.
  final bool externalTickDriven;
  final ValueChanged<String>? onLog;
  final ValueChanged<String>? onError;

  @override
  EngineSurfaceState createState() => EngineSurfaceState();
}

class EngineSurfaceState extends State<EngineSurface> {
  final FocusNode _focusNode = FocusNode(debugLabel: 'engine-surface-focus');
  bool _vsyncScheduled = false;
  bool _frameInFlight = false;
  ui.Image? _frameImage;
  int _lastFrameSerial = -1;
  int _surfaceWidth = 0; // what the layout wants
  int _surfaceHeight = 0;
  int _engineWidth = 0; // what the engine knows
  int _engineHeight = 0;
  int _frameWidth = 0; // what the target has
  int _frameHeight = 0;
  double _devicePixelRatio = 1.0;

  // Everything that waits for an answer takes the number along. An answer to
  // an older one belongs to nobody: what came with it is given back.
  int _epoch = 0;
  _RenderTarget? _target;
  bool _withoutTarget = false; // there is none to be had, so RawImage
  bool _settling = false;

  // One engine, one target: making and taking back happen one after the
  // other, also when the widget of the next page is there already.
  static Future<void>? _targetWork; // the last one that is not done yet

  static Future<T> _inTurn<T>(Future<T> Function() work) {
    final Future<void>? before = _targetWork;
    final Future<T> result = before == null
        ? work()
        : before.then((_) => work());
    late final Future<void> mine;
    mine = result.then<void>((_) {}, onError: (_) {}).whenComplete(() {
      if (identical(_targetWork, mine)) _targetWork = null;
    });
    _targetWork = mine;
    return result;
  }

  Size _lastRequestedLogicalSize = Size.zero;
  double _lastRequestedDpr = 1.0;
  EngineInputEventData? _pendingPointerMoveEvent;
  bool _pointerMoveFlushScheduled = false;

  @override
  void initState() {
    super.initState();
    _reconcilePolling();
  }

  @override
  void didUpdateWidget(covariant EngineSurface oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (oldWidget.bridge != widget.bridge ||
        oldWidget.surfaceMode != widget.surfaceMode) {
      _retireTarget();
    }
    unawaited(_settle());
    if (oldWidget.active != widget.active ||
        oldWidget.bridge != widget.bridge ||
        oldWidget.surfaceMode != widget.surfaceMode ||
        oldWidget.externalTickDriven != widget.externalTickDriven) {
      _reconcilePolling();
    }
  }

  @override
  void dispose() {
    // _vsyncScheduled will simply be ignored once disposed.
    _vsyncScheduled = false;
    _frameImage?.dispose();
    _frameImage = null;
    _retireTarget();
    _focusNode.dispose();
    super.dispose();
  }

  /// What is there now, and what is still being made, is not for us any more.
  void _retireTarget() {
    _epoch++;
    _engineWidth = _engineHeight = 0;
    _withoutTarget = false;
    final _RenderTarget? target = _target;
    _target = null;
    if (target != null) _giveBack(target);
  }

  void _giveBack(_RenderTarget target) {
    unawaited(_inTurn(target.dispose).catchError((_) {}));
  }

  void _reconcilePolling() {
    if (!widget.active || widget.externalTickDriven) {
      _vsyncScheduled = false;
      return;
    }

    _scheduleVsyncPoll();
    unawaited(_pollFrame());
  }

  /// Schedule a single vsync-aligned frame callback.
  /// This replaces Timer.periodic and aligns with Flutter's display refresh.
  void _scheduleVsyncPoll() {
    if (_vsyncScheduled || !widget.active || widget.externalTickDriven) {
      return;
    }
    _vsyncScheduled = true;
    SchedulerBinding.instance.scheduleFrameCallback((_) {
      _vsyncScheduled = false;
      if (!mounted || !widget.active || widget.externalTickDriven) {
        return;
      }
      unawaited(_pollFrame());
      _scheduleVsyncPoll();
    });
  }

  /// Public entry point for the parent tick loop to drive frame polling.
  /// Call this immediately after [EngineBridge.engineTick] completes
  /// to eliminate the dual-timer phase mismatch.
  ///
  /// When [rendered] is provided (non-null), the IOSurface path uses it
  /// directly instead of calling [engineGetFrameRenderedFlag] again.
  /// This avoids the double-read problem where the flag is reset on the
  /// first read and the second read always sees false.
  Future<void> pollFrame({bool? rendered}) =>
      _pollFrame(externalRendered: rendered);

  Future<void> _ensureSurfaceSize(Size size, double devicePixelRatio) async {
    if (!widget.active) {
      return;
    }
    _devicePixelRatio = devicePixelRatio <= 0 ? 1.0 : devicePixelRatio;
    if (defaultTargetPlatform == TargetPlatform.linux) {
      // Linux has no Flutter texture target yet, so every frame is read
      // back through the CPU. Rendering past 1080p only multiplies that
      // readback; the picture is scaled up by Flutter instead. The capped
      // ratio is also what pointer coordinates are scaled by, so input
      // stays in step with the surface.
      final double physW = size.width * _devicePixelRatio;
      final double physH = size.height * _devicePixelRatio;
      double scale = 1.0;
      if (physW > 1920) scale = 1920 / physW;
      if (physH * scale > 1080) scale = 1080 / physH;
      if (scale < 1.0) _devicePixelRatio *= scale;
    }
    final int width = (size.width * _devicePixelRatio).round().clamp(1, 16384);
    final int height = (size.height * _devicePixelRatio).round().clamp(
      1,
      16384,
    );

    _surfaceWidth = width;
    _surfaceHeight = height;
    await _settle();
  }

  /// Brings the engine and the target to the size that the layout wants. Sizes
  /// that come meanwhile are not queued, only the last one is done.
  Future<void> _settle() async {
    if (_settling) return;
    _settling = true;
    try {
      while (mounted &&
          widget.active &&
          _surfaceWidth > 0 &&
          _surfaceHeight > 0) {
        final int epoch = _epoch;
        final EngineBridge bridge = widget.bridge;
        final int width = _surfaceWidth;
        final int height = _surfaceHeight;

        if (_engineWidth != width || _engineHeight != height) {
          final int result = await bridge.engineSetSurfaceSize(
            width: width,
            height: height,
          );
          if (epoch != _epoch) continue;
          if (result != 0) {
            _reportError(
              'engine_set_surface_size failed: result=$result, error=${bridge.engineGetLastError()}',
            );
            return;
          }
          _engineWidth = width;
          _engineHeight = height;
          widget.onLog?.call(
            'surface resized: ${width}x$height (dpr=${_devicePixelRatio.toStringAsFixed(2)})',
          );
          continue;
        }

        final _RenderTarget? target = _target;
        if (target == null) {
          if (_withoutTarget ||
              widget.surfaceMode == EngineSurfaceMode.software) {
            return;
          }
          final EngineSurfaceMode mode = widget.surfaceMode;
          final _RenderTarget? made = await _inTurn(
            // Its turn may come when nobody wants it any more.
            () async => epoch == _epoch && mounted
                ? _makeTarget(bridge, mode, width, height)
                : null,
          );
          if (epoch != _epoch || !mounted) {
            if (made != null) _giveBack(made);
            continue;
          }
          if (made == null) {
            _withoutTarget = true;
            widget.onLog?.call('texture unavailable, fallback to software mode');
            return;
          }
          final ui.Image? previousImage = _frameImage;
          setState(() {
            _target = made;
            _frameImage = null;
            _frameWidth = width;
            _frameHeight = height;
          });
          previousImage?.dispose();
          widget.onLog?.call(
            '${made.kind.name} enabled (textureId=${made.textureId})',
          );
          continue;
        }

        if (target.zeroCopy &&
            (_frameWidth != width || _frameHeight != height)) {
          final bool done = await _inTurn(
            () => _resizeTarget(target, width, height),
          );
          if (epoch != _epoch || !mounted) continue;
          if (!done) {
            _reportError('${target.kind.name} was not resized');
            return;
          }
          setState(() {
            _frameWidth = width;
            _frameHeight = height;
          });
          widget.onLog?.call('${target.kind.name} resized: ${width}x$height');
          continue;
        }
        return;
      }
    } catch (error) {
      // Do not retry a target that cannot be made on every resize.
      _withoutTarget = true;
      if (mounted) _reportError('surface setup failed: $error');
    } finally {
      _settling = false;
    }
  }

  static Future<_RenderTarget?> _makeTarget(
    EngineBridge bridge,
    EngineSurfaceMode mode,
    int width,
    int height,
  ) async {
    if (mode == EngineSurfaceMode.gpuZeroCopy) {
      if (defaultTargetPlatform == TargetPlatform.android) {
        // The plugin hands the surface to the engine, which draws into it from
        // its next frame on.
        final Map<String, dynamic>? made = await bridge.createSurfaceTexture(
          width: width,
          height: height,
        );
        if (made != null) {
          return _RenderTarget(
            _TargetKind.surfaceTexture,
            bridge,
            made['textureId'] as int,
          );
        }
      } else if (defaultTargetPlatform == TargetPlatform.macOS) {
        final Map<String, dynamic>? made = await bridge.createIOSurfaceTexture(
          width: width,
          height: height,
        );
        if (made != null) {
          final _RenderTarget target = _RenderTarget(
            _TargetKind.ioSurface,
            bridge,
            made['textureId'] as int,
          );
          final int result = await bridge.engineSetRenderTargetIOSurface(
            iosurfaceId: made['ioSurfaceID'] as int,
            width: width,
            height: height,
          );
          if (result == 0) return target;
          await target.dispose();
        }
      }
    }
    if (defaultTargetPlatform == TargetPlatform.linux) {
      // The Linux plugin has no texture registrar; asking only throws and
      // spams the log. The readback path below is the Linux path for now.
      return null;
    }
    final int? textureId = await bridge.createTexture(
      width: width,
      height: height,
    );
    return textureId == null
        ? null
        : _RenderTarget(_TargetKind.pixels, bridge, textureId);
  }

  static Future<bool> _resizeTarget(
    _RenderTarget target,
    int width,
    int height,
  ) async {
    if (target.kind == _TargetKind.surfaceTexture) {
      return await target.bridge.resizeSurfaceTexture(
            textureId: target.textureId,
            width: width,
            height: height,
          ) !=
          null;
    }
    final Map<String, dynamic>? result = await target.bridge
        .resizeIOSurfaceTexture(
          textureId: target.textureId,
          width: width,
          height: height,
        );
    return result != null &&
        await target.bridge.engineSetRenderTargetIOSurface(
              iosurfaceId: result['ioSurfaceID'] as int,
              width: width,
              height: height,
            ) ==
            0;
  }

  // --- Frame polling ---

  Future<void> _pollFrame({bool? externalRendered}) async {
    if (!widget.active || _frameInFlight) {
      return;
    }

    _frameInFlight = true;
    final int epoch = _epoch;
    final EngineBridge bridge = widget.bridge;
    try {
      // IOSurface/SurfaceTexture zero-copy mode: just notify Flutter, no pixel transfer
      final _RenderTarget? shown = _target;
      if (shown != null && shown.zeroCopy) {
        // When the caller already checked the flag (external tick-driven
        // mode), use that value directly to avoid the double-read problem.
        // engineGetFrameRenderedFlag resets the flag on read, so a second
        // read would always return false.
        final bool rendered =
            externalRendered ??
            await bridge.engineGetFrameRenderedFlag();
        if (rendered && epoch == _epoch) {
          await bridge.notifyFrameAvailable(textureId: shown.textureId);
        }
        return;
      }

      // Legacy path: read pixels
      final EngineFrameData? frameData = await bridge.engineReadFrame();
      if (frameData == null || !mounted || epoch != _epoch) {
        return;
      }
      final EngineFrameInfo frameInfo = frameData.info;
      final Uint8List rgbaData = frameData.pixels;

      if (frameInfo.width <= 0 || frameInfo.height <= 0) {
        return;
      }
      if (frameInfo.frameSerial == _lastFrameSerial) {
        return;
      }

      final int expectedMinLength = frameInfo.strideBytes * frameInfo.height;
      if (expectedMinLength <= 0 || rgbaData.length < expectedMinLength) {
        _reportError(
          'engine_read_frame_rgba returned insufficient data: '
          'len=${rgbaData.length}, required=$expectedMinLength',
        );
        return;
      }

      final _RenderTarget? target = _target;
      if (target != null) {
        final bool updated = await bridge.updateTextureRgba(
          textureId: target.textureId,
          rgba: rgbaData,
          width: frameInfo.width,
          height: frameInfo.height,
          rowBytes: frameInfo.strideBytes,
        );
        if (!mounted || epoch != _epoch) return;
        if (!updated) {
          _reportError(
            'updateTextureRgba failed, fallback to software mode: '
            '${bridge.engineGetLastError()}',
          );
          _target = null;
          _withoutTarget = true;
          _giveBack(target);
        } else {
          setState(() {
            _frameWidth = frameInfo.width;
            _frameHeight = frameInfo.height;
            _lastFrameSerial = frameInfo.frameSerial;
          });
          return;
        }
      }

      final ui.Image nextImage = await _decodeRgbaFrame(
        rgbaData,
        width: frameInfo.width,
        height: frameInfo.height,
        rowBytes: frameInfo.strideBytes,
      );

      if (!mounted || epoch != _epoch) {
        nextImage.dispose();
        return;
      }

      final ui.Image? previousImage = _frameImage;
      setState(() {
        _frameImage = nextImage;
        _frameWidth = frameInfo.width;
        _frameHeight = frameInfo.height;
        _lastFrameSerial = frameInfo.frameSerial;
      });
      previousImage?.dispose();
    } catch (error) {
      _reportError('surface poll failed: $error');
    } finally {
      _frameInFlight = false;
    }
  }

  Future<ui.Image> _decodeRgbaFrame(
    Uint8List pixels, {
    required int width,
    required int height,
    required int rowBytes,
  }) {
    final Completer<ui.Image> completer = Completer<ui.Image>();
    ui.decodeImageFromPixels(pixels, width, height, ui.PixelFormat.rgba8888, (
      ui.Image image,
    ) {
      completer.complete(image);
    }, rowBytes: rowBytes);
    return completer.future;
  }

  void _reportError(String message) {
    widget.onError?.call(message);
  }

  Widget _buildTextureView(int textureId) {
    // Use physical pixel dimensions, but convert to logical pixels for layout.
    // The Texture widget renders at full physical resolution regardless of
    // the SizedBox logical size, so this only affects aspect ratio calculation.
    final double dpr = _devicePixelRatio > 0 ? _devicePixelRatio : 1.0;
    final int physW = _frameWidth > 0
        ? _frameWidth
        : (_surfaceWidth > 0 ? _surfaceWidth : 1);
    final int physH = _frameHeight > 0
        ? _frameHeight
        : (_surfaceHeight > 0 ? _surfaceHeight : 1);
    final double logicalW = physW / dpr;
    final double logicalH = physH / dpr;
    return FittedBox(
      fit: BoxFit.contain,
      child: SizedBox(
        width: logicalW,
        height: logicalH,
        child: Texture(textureId: textureId, filterQuality: FilterQuality.none),
      ),
    );
  }

  /// Convert Flutter's button bitmask to engine button index.
  /// Flutter: kPrimaryButton=1, kSecondaryButton=2, kMiddleMouseButton=4
  /// Engine:  0=left, 1=right, 2=middle
  static int _flutterButtonsToEngineButton(int buttons) {
    if (buttons & kSecondaryButton != 0) return 1; // right
    if (buttons & kMiddleMouseButton != 0) return 2; // middle
    return 0; // left (default)
  }

  EngineInputEventData _buildPointerEventData({
    required int type,
    required PointerEvent event,
    double? deltaX,
    double? deltaY,
  }) {
    // Map pointer position from Listener's logical coordinate space
    // to the engine surface's physical pixel coordinates.
    //
    // Listener's localPosition is in logical pixels. The engine's
    // EGL surface is sized in physical pixels (logical * dpr), so
    // multiply by dpr to get surface coordinates.
    //
    // The C++ side (DrawDevice::TransformToPrimaryLayerManager)
    // then maps these surface coordinates → primary layer coordinates.
    final double dpr = _devicePixelRatio > 0 ? _devicePixelRatio : 1.0;
    return EngineInputEventData(
      type: type,
      timestampMicros: event.timeStamp.inMicroseconds,
      x: event.localPosition.dx * dpr,
      y: event.localPosition.dy * dpr,
      deltaX: (deltaX ?? event.delta.dx) * dpr,
      deltaY: (deltaY ?? event.delta.dy) * dpr,
      pointerId: event.pointer,
      button: _flutterButtonsToEngineButton(event.buttons),
    );
  }

  void _sendPointer({
    required int type,
    required PointerEvent event,
    double? deltaX,
    double? deltaY,
  }) {
    if (!widget.active) {
      return;
    }
    unawaited(
      _sendInputEvent(
        _buildPointerEventData(
          type: type,
          event: event,
          deltaX: deltaX,
          deltaY: deltaY,
        ),
      ),
    );
  }

  void _sendCoalescedPointerMove(PointerEvent event) {
    if (!widget.active) {
      return;
    }
    _pendingPointerMoveEvent = _buildPointerEventData(
      type: EngineInputEventType.pointerMove,
      event: event,
    );
    if (_pointerMoveFlushScheduled) {
      return;
    }
    _pointerMoveFlushScheduled = true;
    SchedulerBinding.instance.scheduleFrameCallback((_) {
      _pointerMoveFlushScheduled = false;
      if (!mounted || !widget.active) {
        _pendingPointerMoveEvent = null;
        return;
      }
      final EngineInputEventData? pending = _pendingPointerMoveEvent;
      _pendingPointerMoveEvent = null;
      if (pending != null) {
        unawaited(_sendInputEvent(pending));
      }
    });
  }

  void _ensureSurfaceSizeIfNeeded(Size size, double devicePixelRatio) {
    if (!widget.active || !size.isFinite) {
      return;
    }
    final double normalizedDpr = devicePixelRatio <= 0 ? 1.0 : devicePixelRatio;
    if ((_lastRequestedLogicalSize.width - size.width).abs() < 0.01 &&
        (_lastRequestedLogicalSize.height - size.height).abs() < 0.01 &&
        (_lastRequestedDpr - normalizedDpr).abs() < 0.001) {
      return;
    }
    _lastRequestedLogicalSize = size;
    _lastRequestedDpr = normalizedDpr;
    unawaited(_ensureSurfaceSize(size, normalizedDpr));
  }

  Future<void> _sendInputEvent(EngineInputEventData event) async {
    final int result = await widget.bridge.engineSendInput(event);
    if (result != 0) {
      _reportError(
        'engine_send_input failed: result=$result, error=${widget.bridge.engineGetLastError()}',
      );
    }
  }

  KeyEventResult _onKeyEvent(FocusNode node, KeyEvent event) {
    if (!widget.active) {
      return KeyEventResult.ignored;
    }

    final bool isDown = event is KeyDownEvent;
    final bool isUp = event is KeyUpEvent;
    if (!isDown && !isUp) {
      return KeyEventResult.ignored;
    }

    final int type = isDown
        ? EngineInputEventType.keyDown
        : EngineInputEventType.keyUp;
    final int keyCode = event.logicalKey.keyId & 0xFFFFFFFF;
    unawaited(
      _sendInputEvent(
        EngineInputEventData(
          type: type,
          timestampMicros: event.timeStamp.inMicroseconds,
          keyCode: keyCode,
        ),
      ),
    );

    if (isDown &&
        (event.logicalKey == LogicalKeyboardKey.escape ||
            event.logicalKey == LogicalKeyboardKey.goBack)) {
      unawaited(
        _sendInputEvent(
          EngineInputEventData(
            type: EngineInputEventType.back,
            timestampMicros: event.timeStamp.inMicroseconds,
            keyCode: keyCode,
          ),
        ),
      );
    }

    return KeyEventResult.handled;
  }

  @override
  Widget build(BuildContext context) {
    final int? activeTextureId = _target?.textureId;

    return LayoutBuilder(
      builder: (BuildContext context, BoxConstraints constraints) {
        final Size size = Size(constraints.maxWidth, constraints.maxHeight);
        final double dpr = MediaQuery.of(context).devicePixelRatio;
        _ensureSurfaceSizeIfNeeded(size, dpr);

        return Focus(
          focusNode: _focusNode,
          autofocus: true,
          onKeyEvent: _onKeyEvent,
          child: Listener(
            behavior: HitTestBehavior.opaque,
            onPointerDown: (event) {
              _focusNode.requestFocus();
              _sendPointer(
                type: EngineInputEventType.pointerDown,
                event: event,
              );
            },
            onPointerMove: (event) {
              _sendCoalescedPointerMove(event);
            },
            onPointerUp: (event) {
              _sendPointer(type: EngineInputEventType.pointerUp, event: event);
            },
            onPointerHover: (event) {
              _sendCoalescedPointerMove(event);
            },
            onPointerSignal: (PointerSignalEvent signal) {
              if (signal is PointerScrollEvent) {
                _sendPointer(
                  type: EngineInputEventType.pointerScroll,
                  event: signal,
                  deltaX: signal.scrollDelta.dx,
                  deltaY: signal.scrollDelta.dy,
                );
              }
            },
            child: Container(
              color: Colors.black,
              child: Stack(
                fit: StackFit.expand,
                children: [
                  if (activeTextureId != null)
                    _buildTextureView(activeTextureId)
                  else if (_frameImage == null)
                    const SizedBox.shrink()
                  else
                    RawImage(
                      image: _frameImage,
                      fit: BoxFit.contain,
                      filterQuality: FilterQuality.none,
                    ),
                ],
              ),
            ),
          ),
        );
      },
    );
  }
}
