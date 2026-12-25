package org.tvp.kirikiri2

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.view.KeyEvent

/** What the buttons of a pad do: kept by the app, set in a box that the pad itself can work. */
class GamepadMenu(private val activity: Activity) {
    private val store = activity.getSharedPreferences("gamepad", Context.MODE_PRIVATE)
    private var box: AlertDialog? = null

    private fun codes() = IntArray(BUTTONS.size) { i -> store.getInt(BUTTONS[i], FIRST[i]).takeIf { c -> ACTIONS.any { it.first == c } } ?: FIRST[i] }

    fun apply() = EngineHost.setGamepadButtons(codes())

    fun show(row: Int = 0) {
        if (box?.isShowing == true || activity.isFinishing) return
        val codes = codes()
        val rows = BUTTONS.indices.map { i -> "${BUTTONS[i]}:  ${nameOf(codes[i])}" }
        box = AlertDialog.Builder(activity).setTitle(R.string.gamepad)
            .setItems(rows.toTypedArray()) { _, i -> choose(i, codes[i]) }
            .setPositiveButton(R.string.close, null)
            .setNeutralButton(R.string.gamepad_reset) { _, _ ->
                store.edit().clear().apply()
                apply()
                show()
            }.create().apply {
                // A button that has nothing to do in a box shows its row, for makers write other names on them.
                setOnKeyListener { _, key, event ->
                    val i = KEYS.indexOf(key)
                    if (i < 0) return@setOnKeyListener false
                    if (event.action == KeyEvent.ACTION_DOWN && event.repeatCount == 0) {
                        listView.requestFocusFromTouch()
                        listView.setSelection(i)
                    }
                    true
                }
                show()
                listView.requestFocusFromTouch()
                listView.setSelection(row)
            }
    }

    private fun choose(button: Int, now: Int) {
        box = AlertDialog.Builder(activity).setTitle(activity.getString(R.string.gamepad_button, BUTTONS[button]))
            .setSingleChoiceItems(ACTIONS.map { activity.getString(it.second) }.toTypedArray(), ACTIONS.indexOfFirst { it.first == now }) { chosen, i ->
                store.edit().putInt(BUTTONS[button], ACTIONS[i].first).apply()
                apply()
                chosen.dismiss()
                show(button)
            }.setNegativeButton(R.string.gamepad_back) { _, _ -> show(button) }
            .setOnCancelListener { show(button) }.create().apply {
                show()
                listView.requestFocusFromTouch()
                listView.setSelection(ACTIONS.indexOfFirst { it.first == now }.coerceAtLeast(0))
            }
    }

    private fun nameOf(code: Int) = activity.getString(ACTIONS.first { it.first == code }.second)

    private companion object {
        // The order of engine_set_gamepad_buttons()
        val BUTTONS = listOf("A", "B", "X", "Y", "L1", "R1", "L2", "R2", "Select", "Start", "L3", "R3")
        val KEYS = listOf(-1, -1, KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_Y, KeyEvent.KEYCODE_BUTTON_L1, KeyEvent.KEYCODE_BUTTON_R1, KeyEvent.KEYCODE_BUTTON_L2,
            KeyEvent.KEYCODE_BUTTON_R2, KeyEvent.KEYCODE_BUTTON_SELECT, KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_BUTTON_THUMBL, KeyEvent.KEYCODE_BUTTON_THUMBR)
        val FIRST = intArrayOf(0x0D, 0x1B, 0x21, 0x75, 0x71, 0x11, 0x72, 0x11, 0x77, -1, 0, 0)

        // The keys of the game on a PC
        val ACTIONS = listOf(
            0x0D to R.string.pad_confirm, 0x1B to R.string.pad_back, 0x21 to R.string.pad_backlog, 0x75 to R.string.pad_auto, 0x11 to R.string.pad_skip_held, 0x76 to R.string.pad_skip,
            0x71 to R.string.pad_save, 0x72 to R.string.pad_load, 0x77 to R.string.pad_options, 0x7A to R.string.pad_quick_save, 0x7B to R.string.pad_quick_load,
            -1 to R.string.pad_buttons, 0 to R.string.pad_nothing
        )
    }
}
