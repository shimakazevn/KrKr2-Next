import GameController

/// Game controllers: what is pressed goes to the engine as it is, and the game does with it what it does on a PC.
final class Gamepads {
    private struct Pad {
        let id: Int32
        var buttons: UInt32 = 0
        var axes: [Float] = []
    }

    private var pads: [ObjectIdentifier: Pad] = [:]
    private var next: Int32 = 1
    private var held = false

    /// Once a frame, before the engine. quiet: a box of the app is open, so nothing may reach the game.
    func read(quiet: Bool) {
        let controllers = GCController.controllers()
        if controllers.isEmpty && pads.isEmpty { return }
        // The button that closed the box is not one for the game: wait until all are let go.
        if quiet || (held && controllers.contains { $0.extendedGamepad.map { Self.buttons(of: $0) != 0 } ?? false }) {
            if !held { engine_release_gamepads() }
            held = true
            return
        }
        held = false
        var there = Set<ObjectIdentifier>()
        for controller in controllers {
            guard let pad = controller.extendedGamepad else { continue }
            let key = ObjectIdentifier(controller)
            there.insert(key)
            var known = pads[key] ?? Pad(id: next)
            if pads[key] == nil { next += 1 }
            let buttons = Self.buttons(of: pad)
            let axes = [pad.leftThumbstick.xAxis.value, pad.leftThumbstick.yAxis.value, pad.rightThumbstick.xAxis.value, pad.rightThumbstick.yAxis.value,
                        pad.leftTrigger.value, pad.rightTrigger.value]
            if pads[key] != nil && buttons == known.buttons && axes == known.axes { continue }
            known.buttons = buttons
            known.axes = axes
            pads[key] = known
            _ = engine_set_gamepad(known.id, buttons, axes)
        }
        for (key, pad) in pads where !there.contains(key) {
            _ = engine_remove_gamepad(pad.id)
            pads[key] = nil
        }
    }

    /// The app is not in front any more.
    func release() {
        if !pads.isEmpty { engine_release_gamepads() }
    }

    /// cpp/core/environ/Gamepads.h
    static func buttons(of pad: GCExtendedGamepad) -> UInt32 {
        let all: [(GCControllerButtonInput?, UInt32)] = [
            (pad.dpad.up, 0x1), (pad.dpad.down, 0x2), (pad.dpad.left, 0x4), (pad.dpad.right, 0x8),
            (pad.buttonMenu, 0x10), (pad.buttonOptions, 0x20), (pad.leftThumbstickButton, 0x40), (pad.rightThumbstickButton, 0x80),
            (pad.leftShoulder, 0x100), (pad.rightShoulder, 0x200),
            (pad.buttonA, 0x1000), (pad.buttonB, 0x2000), (pad.buttonX, 0x4000), (pad.buttonY, 0x8000)
        ]
        return all.reduce(0) { $1.0?.isPressed == true ? $0 | $1.1 : $0 }
    }
}
