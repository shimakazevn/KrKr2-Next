package org.tvp.kirikiri2

import android.content.Context
import android.hardware.input.InputManager
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import kotlin.math.abs

/**
 * Game controllers: what is pressed goes to the engine as it is, and the game does with it what it does on a PC. Its buttons are those of an Xbox pad by the
 * names that Android gives them, so A is the one that says A, whatever the make.
 */
class Gamepads(context: Context) : InputManager.InputDeviceListener {
    private class Pad {
        var keys = 0
        var hat = 0
        var triggers = 0
        val axes = FloatArray(6)
        fun buttons() = keys or hat
    }

    private val manager = context.getSystemService(Context.INPUT_SERVICE) as InputManager
    private val pads = HashMap<Int, Pad>()

    fun start() {
        manager.registerInputDeviceListener(this, null)
        manager.inputDeviceIds.forEach { onInputDeviceAdded(it) }
    }

    fun stop() {
        manager.unregisterInputDeviceListener(this)
        pads.keys.toList().forEach { onInputDeviceRemoved(it) }
    }

    /** The app is not in front, or a box of its own is open. */
    fun release() {
        for (pad in pads.values) {
            pad.keys = 0
            pad.hat = 0
            pad.triggers = 0
            pad.axes.fill(0f)
        }
        EngineHost.releaseGamepads()
    }

    override fun onInputDeviceAdded(id: Int) {
        val device = InputDevice.getDevice(id) ?: return
        if (isPad(device.sources) && !device.isVirtual) tell(id, padOf(id))
    }

    override fun onInputDeviceChanged(id: Int) = Unit

    override fun onInputDeviceRemoved(id: Int) {
        if (pads.remove(id) != null) EngineHost.removeGamepad(id)
    }

    fun key(event: KeyEvent): Boolean {
        val bit = BUTTONS[event.keyCode] ?: 0
        val trigger = when (event.keyCode) {
            KeyEvent.KEYCODE_BUTTON_L2 -> 1
            KeyEvent.KEYCODE_BUTTON_R2 -> 2
            else -> 0
        }
        // The arrows of a keyboard or a remote control come as the same keys.
        if ((bit == 0 && trigger == 0) || !(isPad(event.source) || KeyEvent.isGamepadButton(event.keyCode))) return false
        val pad = padOf(event.deviceId)
        when (event.action) {
            KeyEvent.ACTION_DOWN -> {
                pad.keys = pad.keys or bit
                pad.triggers = pad.triggers or trigger
            }
            KeyEvent.ACTION_UP -> {
                pad.keys = pad.keys and bit.inv()
                pad.triggers = pad.triggers and trigger.inv()
            }
            else -> return true
        }
        if (event.repeatCount == 0) tell(event.deviceId, pad)
        return true
    }

    fun motion(event: MotionEvent): Boolean {
        if (event.source and InputDevice.SOURCE_JOYSTICK != InputDevice.SOURCE_JOYSTICK || event.actionMasked != MotionEvent.ACTION_MOVE) return false
        val device = event.device
        val pad = padOf(event.deviceId)
        fun axis(which: Int): Float {
            val value = event.getAxisValue(which)
            val flat = device?.getMotionRange(which, event.source)?.flat ?: 0f
            return if (abs(value) > flat) value else 0f
        }
        pad.axes[0] = axis(MotionEvent.AXIS_X)
        pad.axes[1] = -axis(MotionEvent.AXIS_Y)
        pad.axes[2] = axis(MotionEvent.AXIS_Z)
        pad.axes[3] = -axis(MotionEvent.AXIS_RZ)
        pad.axes[4] = maxOf(axis(MotionEvent.AXIS_LTRIGGER), axis(MotionEvent.AXIS_BRAKE))
        pad.axes[5] = maxOf(axis(MotionEvent.AXIS_RTRIGGER), axis(MotionEvent.AXIS_GAS))
        val x = event.getAxisValue(MotionEvent.AXIS_HAT_X)
        val y = event.getAxisValue(MotionEvent.AXIS_HAT_Y)
        pad.hat = (if (y < -0.5f) UP else 0) or (if (y > 0.5f) DOWN else 0) or (if (x < -0.5f) LEFT else 0) or (if (x > 0.5f) RIGHT else 0)
        tell(event.deviceId, pad)
        return true
    }

    private fun padOf(id: Int) = pads.getOrPut(id) { Pad() }

    private fun tell(id: Int, pad: Pad) {
        val axes = pad.axes.copyOf()
        if (pad.triggers and 1 != 0) axes[4] = 1f // a trigger that only knows on and off
        if (pad.triggers and 2 != 0) axes[5] = 1f
        EngineHost.setGamepad(id, pad.buttons(), axes)
    }

    private fun isPad(sources: Int) = sources and InputDevice.SOURCE_GAMEPAD == InputDevice.SOURCE_GAMEPAD ||
        sources and InputDevice.SOURCE_JOYSTICK == InputDevice.SOURCE_JOYSTICK

    private companion object {
        // cpp/core/environ/Gamepads.h
        const val UP = 0x1
        const val DOWN = 0x2
        const val LEFT = 0x4
        const val RIGHT = 0x8
        val BUTTONS = mapOf(
            KeyEvent.KEYCODE_DPAD_UP to UP, KeyEvent.KEYCODE_DPAD_DOWN to DOWN,
            KeyEvent.KEYCODE_DPAD_LEFT to LEFT, KeyEvent.KEYCODE_DPAD_RIGHT to RIGHT,
            KeyEvent.KEYCODE_BUTTON_START to 0x10, KeyEvent.KEYCODE_BUTTON_SELECT to 0x20,
            KeyEvent.KEYCODE_BUTTON_THUMBL to 0x40, KeyEvent.KEYCODE_BUTTON_THUMBR to 0x80,
            KeyEvent.KEYCODE_BUTTON_L1 to 0x100, KeyEvent.KEYCODE_BUTTON_R1 to 0x200,
            KeyEvent.KEYCODE_BUTTON_A to 0x1000, KeyEvent.KEYCODE_BUTTON_B to 0x2000,
            KeyEvent.KEYCODE_BUTTON_X to 0x4000, KeyEvent.KEYCODE_BUTTON_Y to 0x8000
        )
    }
}
