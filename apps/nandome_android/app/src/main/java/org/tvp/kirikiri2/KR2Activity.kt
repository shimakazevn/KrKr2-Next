package org.tvp.kirikiri2

import android.app.Activity
import android.app.ActivityManager
import android.app.AlertDialog
import android.content.Context
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.util.Log
import android.widget.EditText
import android.widget.FrameLayout
import java.io.File
import java.util.Locale

/** What the engine calls by name, see cpp/core/environ/android/AndroidUtils.cpp. */
open class KR2Activity : Activity() {
    // Frames per second that the game asks for: the fastest mode of the display, 90, 120, 165 or what it has. One without a faster mode stays at 60.
    // No other limit, as the user wants it; a Pixel 6 Pro came to 61 of 120 and got very hot. debug.krkr2.fps 60 sets one.
    //
    // Android limits games to 60 unless they ask for more (MaitetsuActivity.surfaceChanged). On a display that keeps running at 120 Hz it does
    // so by dropping frame callbacks, at times several in a row (visible as a 100-150 ms freeze). So the display gets the same rate.
    protected var framesPerSecond = 60
        private set

    private fun preferDisplayMode() {
        val limit = runCatching {
            Runtime.getRuntime().exec(arrayOf("getprop", "debug.krkr2.fps")).inputStream.bufferedReader().readText().trim().toInt()
        }.getOrDefault(1000).coerceAtLeast(60)
        @Suppress("DEPRECATION")
        val display = windowManager.defaultDisplay ?: return
        val current = display.mode
        val mode = display.supportedModes.filter {
            it.physicalWidth == current.physicalWidth &&
                it.physicalHeight == current.physicalHeight &&
                it.refreshRate > 59f && it.refreshRate < limit + 1f
        }.maxByOrNull { it.refreshRate } ?: return
        framesPerSecond = Math.round(mode.refreshRate)
        window.attributes = window.attributes.apply { preferredDisplayModeId = mode.modeId }
        Log.i("krkr2", "display: asks for $framesPerSecond of ${display.supportedModes.map { Math.round(it.refreshRate) }.distinct()}")
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        preferDisplayMode()
        instance = this
        appContext = applicationContext
    }

    override fun onDestroy() {
        if (instance === this) {
            instance = null
        }
        super.onDestroy()
    }

    companion object {
        private const val TAG = "krkr2"

        @Volatile
        private var instance: KR2Activity? = null

        @Volatile
        private var appContext: Context? = null

        @JvmStatic
        fun GetInstance(): KR2Activity? {
            return instance
        }

        @JvmStatic
        fun updateMemoryInfo() {
            // No-op; memory info is fetched on demand via ActivityManager.
        }

        @JvmStatic
        fun getAvailMemory(): Long {
            val ctx = appContext ?: return 0L
            val am = ctx.getSystemService(Context.ACTIVITY_SERVICE) as? ActivityManager
            val info = ActivityManager.MemoryInfo()
            am?.getMemoryInfo(info)
            return info.availMem
        }

        @JvmStatic
        fun getUsedMemory(): Long {
            // Self (this process) PSS in bytes, not device-wide: the native
            // memory governor compares this against the engine's own budget.
            return android.os.Debug.getPss() * 1024L
        }

        @JvmStatic
        fun getDeviceId(): String {
            val ctx = appContext ?: return ""
            return Settings.Secure.getString(ctx.contentResolver, Settings.Secure.ANDROID_ID) ?: ""
        }

        @JvmStatic
        fun GetVersion(): String {
            val ctx = appContext ?: return ""
            return try {
                val pm = ctx.packageManager
                val pkg = ctx.packageName
                val pi = if (Build.VERSION.SDK_INT >= 33) {
                    pm.getPackageInfo(pkg, android.content.pm.PackageManager.PackageInfoFlags.of(0))
                } else {
                    @Suppress("DEPRECATION")
                    pm.getPackageInfo(pkg, 0)
                }
                pi.versionName ?: ""
            } catch (e: Exception) {
                ""
            }
        }

        @JvmStatic
        fun getLocaleName(): String {
            return Locale.getDefault().language
        }

        @JvmStatic
        fun getStoragePath(): Array<String> {
            val ctx = appContext ?: return emptyArray()
            val paths = mutableListOf<String>()
            ctx.getExternalFilesDirs(null)?.forEach { file ->
                if (file != null) paths.add(file.absolutePath)
            }
            val internal = ctx.filesDir
            if (internal != null) paths.add(internal.absolutePath)
            return paths.toTypedArray()
        }

        @JvmStatic
        fun isWritableNormalOrSaf(path: String): Boolean {
            return try {
                val file = File(path)
                if (!file.exists()) {
                    file.mkdirs()
                }
                file.canWrite()
            } catch (e: Exception) {
                false
            }
        }

        @JvmStatic
        fun CreateFolders(path: String): Boolean {
            return try {
                File(path).mkdirs()
            } catch (e: Exception) {
                false
            }
        }

        @JvmStatic
        fun WriteFile(path: String, data: ByteArray): Boolean {
            return try {
                File(path).writeBytes(data)
                true
            } catch (e: Exception) {
                false
            }
        }

        @JvmStatic
        fun DeleteFile(path: String): Boolean {
            return try {
                File(path).delete()
            } catch (e: Exception) {
                false
            }
        }

        @JvmStatic
        fun RenameFile(from: String, to: String): Boolean {
            return try {
                File(from).renameTo(File(to))
            } catch (e: Exception) {
                false
            }
        }

        @JvmStatic
        fun MessageController(adType: Int, arg1: Int, arg2: Int) {
            Log.d(TAG, "MessageController ignored: $adType $arg1 $arg2")
        }

        private val uiHandler = Handler(Looper.getMainLooper())

        @JvmStatic
        fun ShowMessageBox(title: String, message: String, buttons: Array<String>) {
            val ctx = instance ?: run {
                Log.w(TAG, "ShowMessageBox: no activity, auto-confirming")
                nativeOnMessageBoxResult(0)
                return
            }
            uiHandler.post {
                try {
                    val builder = AlertDialog.Builder(ctx)
                        .setTitle(title)
                        .setMessage(message)
                        .setCancelable(false)
                    if (buttons.isNotEmpty()) {
                        builder.setPositiveButton(buttons[0]) { _, _ -> nativeOnMessageBoxResult(0) }
                    }
                    if (buttons.size >= 2) {
                        builder.setNeutralButton(buttons[1]) { _, _ -> nativeOnMessageBoxResult(1) }
                    }
                    if (buttons.size >= 3) {
                        builder.setNegativeButton(buttons[2]) { _, _ -> nativeOnMessageBoxResult(2) }
                    }
                    builder.show()
                } catch (e: Exception) {
                    Log.e(TAG, "ShowMessageBox failed", e)
                    nativeOnMessageBoxResult(0)
                }
            }
        }

        @JvmStatic
        fun ShowInputBox(title: String, prompt: String, initText: String, buttons: Array<String>) {
            val ctx = instance ?: run {
                Log.w(TAG, "ShowInputBox: no activity, auto-confirming")
                nativeOnInputBoxResult(0, initText)
                return
            }
            uiHandler.post {
                try {
                    val dp24 = (24 * ctx.resources.displayMetrics.density).toInt()
                    val container = FrameLayout(ctx).apply {
                        setPadding(dp24, 0, dp24, 0)
                    }
                    val editText = EditText(ctx).apply {
                        setText(initText)
                        setSelection(text.length)
                    }
                    container.addView(editText, FrameLayout.LayoutParams(
                        FrameLayout.LayoutParams.MATCH_PARENT,
                        FrameLayout.LayoutParams.WRAP_CONTENT
                    ))
                    val builder = AlertDialog.Builder(ctx)
                        .setTitle(title)
                        .setMessage(prompt)
                        .setView(container)
                        .setCancelable(false)
                    if (buttons.isNotEmpty()) {
                        builder.setPositiveButton(buttons[0]) { _, _ ->
                            nativeOnInputBoxResult(0, editText.text.toString())
                        }
                    }
                    if (buttons.size >= 2) {
                        builder.setNegativeButton(buttons[1]) { _, _ ->
                            nativeOnInputBoxResult(1, editText.text.toString())
                        }
                    }
                    if (buttons.size >= 3) {
                        builder.setNeutralButton(buttons[2]) { _, _ ->
                            nativeOnInputBoxResult(2, editText.text.toString())
                        }
                    }
                    val dialog = builder.create()
                    dialog.window?.setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_STATE_VISIBLE)
                    dialog.show()
                    editText.requestFocus()
                } catch (e: Exception) {
                    Log.e(TAG, "ShowInputBox failed", e)
                    nativeOnInputBoxResult(0, initText)
                }
            }
        }

        @JvmStatic
        fun hideTextInput() {
        }

        @JvmStatic
        fun showTextInput(x: Int, y: Int, w: Int, h: Int) {
        }

        @JvmStatic
        fun exit() {
            instance?.let { it.runOnUiThread { it.finish() } }
        }

        @JvmStatic
        private external fun nativeOnMessageBoxResult(result: Int)

        @JvmStatic
        private external fun nativeOnInputBoxResult(result: Int, text: String)
    }
}
