package org.tvp.kirikiri2

import android.app.Activity
import android.app.AlertDialog
import android.os.Bundle
import android.text.format.Formatter
import android.view.View
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.Switch
import android.widget.TextView
import kotlin.concurrent.thread

/** The patches that lie over the game, the highest first: hold the icon of the game, "Bản vá". What changes here counts from the next start. */
class PatchesActivity : Activity() {
    private lateinit var list: LinearLayout
    private var busy = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        title = getString(R.string.patches)
        val edge = (16 * resources.displayMetrics.density).toInt()
        list = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(edge, edge, edge, edge)
        }
        setContentView(ScrollView(this).apply {
            fitsSystemWindows = true
            addView(list)
        })
    }

    override fun onResume() {
        super.onResume()
        work { Patches.openLast(this) }
    }

    private fun work(what: () -> Patches.Status?) {
        if (busy) return
        busy = true
        thread {
            val status = runCatching(what).getOrNull()
            runOnUiThread {
                busy = false
                if (!isDestroyed) show(status)
            }
        }
    }

    private fun text(s: String, size: Float = 14f) = list.addView(TextView(this).apply {
        text = s
        textSize = size
        setTextIsSelectable(true)
        setPadding(0, 6, 0, 6)
    })

    private fun button(label: String, on: Boolean = true, action: () -> Unit) = list.addView(Button(this).apply {
        text = label
        isEnabled = on
        setOnClickListener { action() }
    })

    private fun show(status: Patches.Status?) {
        list.removeAllViews()
        if (status == null || status.layers.isEmpty()) return text(getString(R.string.patches_none))
        text(getString(if (Patches.running.isNotEmpty() && Patches.running != status.key) R.string.patches_restart else R.string.patches_order))
        for (l in status.layers) {
            val name = getString(when (l.kind) {
                "download" -> R.string.layer_download
                "xp3" -> R.string.layer_xp3
                "dat" -> R.string.layer_dat
                "patch3" -> R.string.layer_patch3
                else -> R.string.layer_base
            })
            if (l.kind == "base" || !l.there) text(if (l.there) name else getString(R.string.layer_absent, name), 17f)
            else list.addView(Switch(this).apply {
                text = name
                textSize = 17f
                isChecked = !l.off && l.agreed
                isEnabled = l.problem.isEmpty()
                setOnClickListener { if (isChecked && !l.agreed) warn(l) else work { Patches.turn(l.kind, isChecked) } }
            })
            if (!l.there) continue
            text(listOfNotNull(
                getString(when {
                    l.active -> R.string.layer_active
                    l.problem == "damaged" || l.problem == "gone" -> R.string.layer_damaged
                    l.problem == "older than the data" -> R.string.layer_older
                    l.problem == "other data" -> R.string.layer_other_data
                    else -> R.string.layer_off
                }),
                l.version.takeIf { it.isNotEmpty() }?.let { getString(R.string.layer_version, it) },
                l.size.takeIf { it > 0 }?.let { Formatter.formatFileSize(this, it) },
                l.path,
                l.sha256.takeIf { it.isNotEmpty() }?.let { "SHA-256 $it" }).joinToString("\n"))
        }
        if (status.gaveUp.isNotEmpty()) text(getString(R.string.gave_up, status.gaveUp))
        text(getString(when (Patches.checked(this)) {
            "unset" -> R.string.checked_unset
            "otherdata" -> R.string.checked_other_data
            "none", "offer" -> R.string.checked_fine
            "skipped" -> R.string.checked_skipped
            "needsapp" -> R.string.checked_app
            "invalid", "unsigned", "old", "channel" -> R.string.checked_invalid
            "offline" -> R.string.checked_offline
            else -> R.string.checked_never
        }))
        button(getString(R.string.rescan)) { work { Patches.scan() } }
        button(if (status.canRestore) getString(R.string.restore_to, status.previous) else getString(R.string.restore), status.canRestore) { work { Patches.restore() } }
    }

    private fun warn(layer: Patches.Layer) {
        AlertDialog.Builder(this).setTitle(R.string.foreign_title).setMessage(getString(R.string.foreign_text, layer.path))
            .setPositiveButton(R.string.foreign_use) { _, _ -> work { Patches.agree(layer); Patches.turn(layer.kind, true) } }
            .setNegativeButton(R.string.foreign_leave) { _, _ -> work { Patches.scan() } }
            .setOnCancelListener { work { Patches.scan() } }.show()
    }
}
