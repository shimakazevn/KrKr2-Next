package org.tvp.kirikiri2

import android.Manifest
import android.app.AlertDialog
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Environment
import android.os.Process
import android.os.SystemClock
import android.provider.DocumentsContract
import android.provider.Settings
import android.util.Log
import android.view.Choreographer
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowManager
import android.widget.FrameLayout
import android.widget.ProgressBar
import android.widget.Toast
import android.window.OnBackInvokedDispatcher
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.concurrent.thread

/** Opens the game right away and lets the engine draw straight into the window. */
class NandomeActivity : KR2Activity(), SurfaceHolder.Callback, Choreographer.FrameCallback {
    private lateinit var surfaceView: SurfaceView
    private var surfaceNumber = 0L
    private lateinit var progress: ProgressBar
    private var dialog: AlertDialog? = null
    private var width = 0
    private var height = 0
    private var hasSurface = false
    private lateinit var pictures: PictureNotice
    private val gamepads by lazy { Gamepads(this) }
    private val gamepadMenu by lazy { GamepadMenu(this) }
    private var quitting = false
    private var patchBusy = false
    private var createdAt = 0L
    private var container: File? = null // the file that holds the archives, and where in it the patch lies that came with them
    private var packagedAt = 0L
    private var packagedSize = 0L
    private var resumed = false
    private var ticking = false
    private var lastFrameNanos = 0L
    private var lastX = 0f
    private var lastY = 0f

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        createdAt = SystemClock.elapsedRealtime()
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        if (Build.VERSION.SDK_INT >= 28) {
            window.attributes = window.attributes.apply {
                layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
            }
        }
        if (Build.VERSION.SDK_INT >= 33) {
            onBackInvokedDispatcher.registerOnBackInvokedCallback(
                OnBackInvokedDispatcher.PRIORITY_DEFAULT) { goBack() }
        }
        surfaceView = SurfaceView(this)
        surfaceView.holder.addCallback(this)
        surfaceView.setOnTouchListener { _, event -> onGameTouch(event) }
        progress = ProgressBar(this)
        val wrap = FrameLayout.LayoutParams.WRAP_CONTENT
        pictures = PictureNotice(this)
        setContentView(FrameLayout(this).apply {
            addView(surfaceView)
            addView(progress, FrameLayout.LayoutParams(wrap, wrap, android.view.Gravity.CENTER))
            addView(pictures.view, pictures.place)
        })
    }

    override fun onResume() {
        super.onResume()
        resumed = true
        if (running) EngineHost.setPaused(false)
        lookForPatches()
        update()
    }

    override fun onPause() {
        resumed = false
        stopFrames()
        if (running) EngineHost.setPaused(true)
        super.onPause()
    }

    override fun onDestroy() {
        super.onDestroy()
        if (running) gamepads.stop()
        // The engine cannot start twice in one process. When the system merely
        // replaces this activity, the next one goes on with the running game.
        if (quitting) Process.killProcess(Process.myPid())
    }

    private fun quit() {
        quitting = true
        finish()
    }

    override fun dispatchKeyEvent(event: KeyEvent): Boolean = (running && gamepads.key(event)) || super.dispatchKeyEvent(event)

    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean = (running && gamepads.motion(event)) || super.dispatchGenericMotionEvent(event)

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (!hasFocus) gamepads.release()
        if (hasFocus) hideSystemBars()
    }

    @Suppress("DEPRECATION")
    private fun hideSystemBars() {
        window.decorView.systemUiVisibility = View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
            View.SYSTEM_UI_FLAG_FULLSCREEN or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or
            View.SYSTEM_UI_FLAG_LAYOUT_STABLE or View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN or
            View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
    }

    // --- Surface

    override fun surfaceCreated(holder: SurfaceHolder) = Unit

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, w: Int, h: Int) {
        width = w
        height = h
        hasSurface = true
        // Since Android 15 games get 60 frames per second unless they ask for more.
        if (framesPerSecond > 60 && Build.VERSION.SDK_INT >= 30)
            holder.surface.setFrameRate(framesPerSecond.toFloat(), Surface.FRAME_RATE_COMPATIBILITY_DEFAULT)
        surfaceNumber = EngineHost.setSurface(holder.surface, w, h)
        update()
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        hasSurface = false
        stopFrames()
        // An activity that comes after this one may have given its own already.
        EngineHost.dropSurface(surfaceNumber)
        surfaceNumber = 0L
    }

    // --- Start

    /** Brings the game as far as the current state allows. */
    private fun update() {
        if (!resumed || !hasSurface) return
        if (opened) {
            startFrames()
            return
        }
        if (dialog?.isShowing == true) return
        if (BuildConfig.ENGINE_TEST) {
            val own = getExternalFilesDir(null)
            val data = File(own, DATA_FILE).takeIf { it.isFile }?.let { gameInDataFile(it) }
            if (data != null) return prepare(data)
            File(own, "data.xp3").takeIf { it.isFile }?.let { open(it.path) }
            return
        }
        embeddedGame()?.let { return prepare(it) }
        if (!hasFileAccess()) {
            ask(R.string.permission_text, R.string.grant) { requestFileAccess() }
            return
        }
        val path = findGame()
        if (path == null) {
            ask(R.string.setup_text, R.string.choose_folder) {
                @Suppress("DEPRECATION")
                startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), REQUEST_FOLDER)
            }
            return
        }
        prepare(path)
    }

    /** Settles which patches lie over the game, then opens it. Whatever goes wrong here, the game opens. */
    private fun prepare(path: String) {
        if (patchSettled) return open(path)
        if (patchBusy) return
        patchBusy = true
        val game = File(path).parentFile!!
        val own = getExternalFilesDir(null)
        // Beside the data file, or in the folder of the app. A game in a folder of its own keeps its
        // patch.xp3 as one of its archives, as on a PC: there only the folder of the app counts.
        val places = listOfNotNull(container?.parentFile?.takeIf { it.path != applicationInfo.sourceDir.substringBeforeLast('/') }, own)
            .distinct().filter { it != game }
        thread {
            var asks = emptyList<Patches.Layer>()
            try {
                val status = Patches.open(this, game, container, packagedAt, packagedSize, places)
                if (!BuildConfig.ENGINE_TEST) asks = status.layers.filter { it.asks }
            } catch (e: Exception) {
                Log.w("krkr2", "patches", e)
            }
            runOnUiThread {
                if (!isDestroyed) askForeign(asks) { patchDone() }
            }
        }
    }

    /** Patches of the user count only after a yes, because they can hold scripts; each file is asked for once. */
    private fun askForeign(layers: List<Patches.Layer>, then: () -> Unit) {
        val layer = layers.firstOrNull() ?: return then()
        val go = { yes: Boolean ->
            thread {
                runCatching { if (yes) Patches.agree(layer) else Patches.turn(layer.kind, false) }
                runOnUiThread { if (!isDestroyed) askForeign(layers.drop(1), then) }
            }
        }
        dialog = AlertDialog.Builder(this).setTitle(R.string.foreign_title)
            .setMessage(getString(R.string.foreign_text, layer.path)).setCancelable(false)
            .setPositiveButton(R.string.foreign_use) { _, _ -> go(true) }
            .setNegativeButton(R.string.foreign_leave) { _, _ -> go(false) }.show()
    }

    private fun patchDone() {
        patchBusy = false
        patchSettled = true
        update()
    }

    /**
     * Asks the server while the game loads: nothing waits for it. The answer shows only over a title
     * that nobody has touched yet; whoever plays already is asked at a later start.
     */
    private fun lookForUpdate() {
        if (BuildConfig.PATCH_MANIFEST_URL.isEmpty()) return
        if (BuildConfig.ENGINE_TEST && !BuildConfig.TEST_SERVER) return
        thread {
            val offer = runCatching { Patches.check(this) }.getOrNull()
            Log.i("krkr2", "update check: ${Patches.checked(this)}")
            if (offer != null) runOnUiThread { waiting = offer }
        }
    }

    /** With every frame: [waiting] shows when the title has stood still for a while. */
    private fun offerAtTitle(now: Long) {
        if (!settled && firstPicture != 0L && now - firstPicture > SETTLED_NANOS) {
            settled = true
            thread { runCatching { Patches.started() } }
        }
        val offer = waiting ?: return
        if (touched) waiting = null
        else if (settled && dialog?.isShowing != true) {
            waiting = null
            if (BuildConfig.ENGINE_TEST) downloadUpdate(offer) else offerUpdate(offer)
        }
    }

    private fun offerUpdate(offer: Patches.Offer, text: Int = R.string.update_text) {
        val more = if (offer.changelog.isEmpty()) "" else "\n\n" + offer.changelog
        dialog = AlertDialog.Builder(this).setTitle(R.string.update_title)
            .setMessage(getString(text, megabytes(offer.size)) + more).setCancelable(false)
            .setPositiveButton(R.string.update_now) { _, _ -> downloadUpdate(offer) }
            .setNeutralButton(R.string.skip_version) { d, _ ->
                thread { runCatching { Patches.skip(offer) } }
                d.dismiss()
            }
            .setNegativeButton(R.string.later, null).show()
    }

    private fun downloadUpdate(offer: Patches.Offer) {
        val stop = AtomicBoolean()
        val bar = ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal).apply { max = 1000 }
        val edge = (24 * resources.displayMetrics.density).toInt()
        val shown = AlertDialog.Builder(this).setTitle(R.string.updating).setCancelable(false)
            .setView(FrameLayout(this).apply {
                setPadding(edge, edge / 2, edge, 0)
                addView(bar)
            })
            .setNegativeButton(R.string.later) { _, _ -> stop.set(true) }.show()
        dialog = shown
        thread {
            var failed = false
            try {
                Patches.download(offer) { done ->
                    bar.post { bar.progress = (done * 1000 / offer.size).toInt() }
                    !stop.get()
                }
            } catch (e: Exception) {
                Log.w("krkr2", "update failed", e)
                failed = true
            }
            runOnUiThread {
                if (isDestroyed) return@runOnUiThread
                shown.dismiss()
                if (BuildConfig.ENGINE_TEST) Log.i("krkr2", "update ended: ${if (failed) "failed" else if (stop.get()) "stopped" else "done"}")
                else if (failed) { if (!stop.get()) offerUpdate(offer, R.string.update_failed) }
                else if (!stop.get()) offerRestart(offer)
            }
        }
    }

    /** The running game keeps the patches it has; the new one counts from the next start. */
    private fun offerRestart(offer: Patches.Offer) {
        thread { runCatching { Patches.scan().key }.getOrNull()?.let { runOnUiThread { toldKey = it } } }
        dialog = AlertDialog.Builder(this).setTitle(getString(R.string.update_ready, offer.version)).setMessage(R.string.update_ready_text)
            .setPositiveButton(R.string.restart) { _, _ ->
                packageManager.getLaunchIntentForPackage(packageName)?.component?.let { startActivity(Intent.makeRestartActivityTask(it)) }
                Process.killProcess(Process.myPid())
            }
            .setNegativeButton(R.string.later, null).show()
    }

    /** What lies there now against what the running game has: a new patch counts from the next start. */
    private fun lookForPatches() {
        if (BuildConfig.ENGINE_TEST || Patches.running.isEmpty()) return
        thread {
            val key = runCatching { Patches.openLast(this)?.key }.getOrNull() ?: return@thread
            if (key != toldKey && key != Patches.running) runOnUiThread {
                toldKey = key
                if (!isDestroyed) Toast.makeText(this, R.string.patches_changed, Toast.LENGTH_LONG).show()
            }
        }
    }

    private fun megabytes(bytes: Long) = ((bytes + (1 shl 20) - 1) shr 20).toInt()

    private fun open(path: String) {
        opened = true
        var cache = cacheDir.path
        if (patchSettled) {
            runCatching { Patches.starting() }
            EngineHost.mountPatches().toString(Charsets.UTF_8).takeIf { it.isNotEmpty() }?.let { cache = it }
            runCatching {
                val status = Patches.scan()
                Patches.running = status.key
                Log.i("krkr2", "patches: ${Patches.told(status)}, start ${SystemClock.elapsedRealtime() - createdAt} ms")
            }
        }
        if (EngineHost.open(applicationContext, path, filesDir.path, cache, width, height)) startFrames()
        else return fail()
        lookForUpdate()
    }

    private fun ask(text: Int, button: Int, action: () -> Unit) {
        dialog = AlertDialog.Builder(this).setTitle(R.string.app_name).setMessage(text).setCancelable(false)
            .setPositiveButton(button) { _, _ -> action() }
            .setNegativeButton(R.string.close) { _, _ -> quit() }
            .show()
    }

    private fun fail() {
        stopFrames()
        dialog = AlertDialog.Builder(this).setTitle(R.string.start_failed).setMessage(EngineHost.lastError())
            .setCancelable(false).setPositiveButton(R.string.close) { _, _ -> quit() }.show()
    }

    private fun hasFileAccess(): Boolean =
        if (Build.VERSION.SDK_INT >= 30) Environment.isExternalStorageManager()
        else checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED

    private fun requestFileAccess() {
        if (Build.VERSION.SDK_INT >= 30) {
            startActivity(Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                Uri.parse("package:$packageName")))
        } else {
            requestPermissions(arrayOf(Manifest.permission.WRITE_EXTERNAL_STORAGE,
                Manifest.permission.READ_EXTERNAL_STORAGE), REQUEST_PERMISSION)
        }
    }

    /**
     * The game data of an all-in-one package (see mobile/asset_pack/build_app.py).
     * The archives are stored uncompressed and read from the APK itself. They appear
     * in the app's own folder, which also holds the saves; an archive that really
     * lies there replaces the one of the package.
     */
    private fun embeddedGame(): String? {
        val names = assets.list(EMBEDDED_FOLDER)?.filter { it.endsWith(".xp3") }.orEmpty()
        if ("data.xp3" !in names) return null
        val folder = getExternalFilesDir(null) ?: filesDir
        for (name in names) {
            assets.openFd("$EMBEDDED_FOLDER/$name").use {
                EngineHost.embed(File(folder, name).path, applicationInfo.sourceDir, it.startOffset, it.length)
                container = File(applicationInfo.sourceDir)
                if (name == PATCH) {
                    packagedAt = it.startOffset
                    packagedSize = it.length
                }
            }
        }
        return File(folder, "data.xp3").path
    }

    /**
     * The single data file made by mobile/asset_pack/build_data.py. Its archives
     * appear in the folder next to it that is named like it without ".dat". The
     * saves go there too, so they outlive the app.
     */
    private fun gameInDataFile(data: File): String? {
        val entries = try {
            readIndex(data)
        } catch (e: IOException) {
            Log.e("krkr2", "unusable data file $data", e)
            return null
        }
        if (entries.none { it.name == "data.xp3" }) return null
        val folder = File(data.parentFile, data.nameWithoutExtension).apply { mkdirs() }
        for (e in entries) EngineHost.embed(File(folder, e.name).path, data.path, e.offset, e.size)
        container = data
        entries.firstOrNull { it.name == PATCH }?.let {
            packagedAt = it.offset
            packagedSize = it.size
        }
        return File(folder, "data.xp3").path
    }

    private class Entry(val name: String, val offset: Long, val size: Long)

    private fun readIndex(data: File): List<Entry> = RandomAccessFile(data, "r").use { file ->
        val head = ByteArray(12).also { file.readFully(it) }
        val size = ByteBuffer.wrap(head).order(ByteOrder.LITTLE_ENDIAN).getInt(8)
        if (String(head, 0, 8, Charsets.US_ASCII) != "MTSUDAT1" || size !in 1..65536) throw IOException("not a data file")
        val index = ByteBuffer.wrap(ByteArray(size).also { file.readFully(it) }).order(ByteOrder.LITTLE_ENDIAN)
        val entries = mutableListOf<Entry>()
        try {
            while (index.hasRemaining()) {
                val name = ByteArray(index.short.toInt()).also { index.get(it) }
                entries += Entry(String(name, Charsets.UTF_8), index.long, index.long)
            }
        } catch (e: RuntimeException) {
            throw IOException("damaged index", e)
        }
        // A download that was cut off.
        if (entries.any { it.offset < 0 || it.size < 0 || it.offset + it.size > file.length() }) {
            throw IOException("file is incomplete")
        }
        entries
    }

    /** The folder the user chose, else one of the usual places. */
    private fun findGame(): String? {
        val chosen = getPreferences(MODE_PRIVATE).getString(KEY_FOLDER, null)
        @Suppress("DEPRECATION")
        val storage = Environment.getExternalStorageDirectory()
        val dataPlaces = listOfNotNull(chosen?.let { File(it) }, storage, File(storage, "Download"),
            getExternalFilesDir(null))
        dataPlaces.map { File(it, DATA_FILE) }.firstOrNull { it.isFile }?.let { data ->
            gameInDataFile(data)?.let { return it }
        }
        val places = listOfNotNull(chosen?.let { File(it) }, getExternalFilesDir(null),
            File(storage, "Nandome"), File(storage, "Download/Nandome"))
        return places.map { File(it, "data.xp3") }.firstOrNull { it.isFile }?.path
    }

    @Deprecated("Deprecated in Java")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        @Suppress("DEPRECATION")
        super.onActivityResult(requestCode, resultCode, data)
        val uri = data?.data ?: return
        if (requestCode != REQUEST_FOLDER || resultCode != RESULT_OK) return
        val folder = folderOf(uri)
        if (folder != null && (File(folder, "data.xp3").isFile || File(folder, DATA_FILE).isFile)) {
            getPreferences(MODE_PRIVATE).edit().putString(KEY_FOLDER, folder.path).apply()
        } else {
            Toast.makeText(this, R.string.not_a_game, Toast.LENGTH_LONG).show()
        }
    }

    /** The engine needs real paths: "primary:Games/X" -> /storage/emulated/0/Games/X */
    private fun folderOf(uri: Uri): File? {
        val id = DocumentsContract.getTreeDocumentId(uri)
        if (id.startsWith("raw:")) return File(id.substring(4))
        val volume = id.substringBefore(':', "")
        val path = id.substringAfter(':', "")
        @Suppress("DEPRECATION")
        val root = when (volume) {
            "" -> return null
            "primary" -> Environment.getExternalStorageDirectory()
            else -> File("/storage/$volume")
        }
        return File(root, path)
    }

    // --- Frames

    private fun startFrames() {
        if (ticking) return
        ticking = true
        lastFrameNanos = 0L
        Choreographer.getInstance().postFrameCallback(this)
    }

    private fun stopFrames() {
        ticking = false
        Choreographer.getInstance().removeFrameCallback(this)
    }

    override fun doFrame(frameTimeNanos: Long) {
        if (!ticking) return
        if (!running) {
            when (EngineHost.startupState()) {
                EngineHost.RUNNING -> {
                    running = true
                    gamepadMenu.apply()
                    gamepads.start()
                    EngineHost.setFrameRate(framesPerSecond)
                    // The app may have been in the background meanwhile.
                    EngineHost.setPaused(false)
                }
                EngineHost.FAILED -> return fail()
            }
        }
        if (running) {
            val delta = if (lastFrameNanos == 0L) 16 else ((frameTimeNanos - lastFrameNanos) / 1_000_000L).toInt()
            lastFrameNanos = frameTimeNanos
            if (!EngineHost.tick(delta.coerceIn(1, 100))) {
                stopFrames()
                quit()
                return
            }
            if (EngineHost.takeCloseRequest()) askToClose()
            if (EngineHost.takeGamepadMenu() && dialog?.isShowing != true) gamepadMenu.show()
            EngineHost.takeSavedPicture()?.let { pictures.saved(File(String(it, Charsets.UTF_8))) }
            if (progress.visibility == View.VISIBLE && EngineHost.frameRendered()) {
                progress.visibility = View.GONE
                if (firstPicture == 0L) {
                    firstPicture = frameTimeNanos
                    Log.i("krkr2", "first picture ${SystemClock.elapsedRealtime() - createdAt} ms")
                }
            }
            offerAtTitle(frameTimeNanos)
        }
        Choreographer.getInstance().postFrameCallback(this)
    }

    // --- Input

    private fun onGameTouch(event: MotionEvent): Boolean {
        if (!running) return true
        touched = true
        val index = event.actionIndex
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN ->
                send(EngineHost.POINTER_DOWN, event, index)
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP -> send(EngineHost.POINTER_UP, event, index)
            MotionEvent.ACTION_CANCEL -> // it is the end of all of them
                for (i in 0 until event.pointerCount) send(EngineHost.POINTER_UP, event, i)
            MotionEvent.ACTION_MOVE ->
                for (i in 0 until event.pointerCount) send(EngineHost.POINTER_MOVE, event, i)
        }
        return true
    }

    private fun send(type: Int, event: MotionEvent, index: Int) {
        val x = event.getX(index)
        val y = event.getY(index)
        val move = type == EngineHost.POINTER_MOVE
        EngineHost.input(type, event.getPointerId(index), x, y, if (move) x - lastX else 0f,
            if (move) y - lastY else 0f, event.eventTime * 1000)
        lastX = x
        lastY = y
    }

    @Deprecated("Deprecated in Java")
    override fun onBackPressed() = goBack() // up to Android 12

    /** Back is the game's own "back" (the right mouse button on a PC); it never ends the game. */
    private fun goBack() {
        if (running) EngineHost.input(EngineHost.BACK, 0, surfaceView.width / 2f,
            surfaceView.height / 2f, 0f, 0f, SystemClock.uptimeMillis() * 1000)
        else askToQuit()
    }

    private fun askToQuit() {
        if (dialog?.isShowing == true) return
        dialog = AlertDialog.Builder(this).setMessage(R.string.quit_question)
            .setPositiveButton(R.string.quit) { _, _ -> quit() }
            .setNegativeButton(R.string.cancel, null).show()
    }

    /** The button of the game itself was pressed: it plays on behind the question. */
    private fun askToClose() {
        if (dialog?.isShowing == true || isFinishing) return
        dialog = AlertDialog.Builder(this).setTitle(R.string.quit_question).setMessage(R.string.quit_warning)
            .setPositiveButton(R.string.quit) { _, _ -> EngineHost.confirmClose() }
            .setNegativeButton(R.string.stay, null).show()
    }

    private companion object {
        // The state of the engine, which outlives an activity.
        var opened = false
        var running = false
        var patchSettled = false
        var toldKey = ""
        var waiting: Patches.Offer? = null // an update that nobody was asked about yet
        var touched = false
        var settled = false
        var firstPicture = 0L

        const val SETTLED_NANOS = 4_000_000_000L

        const val REQUEST_FOLDER = 1
        const val REQUEST_PERMISSION = 2
        const val DATA_FILE = "Nandome.dat"
        const val PATCH = "patch.xp3"
        const val EMBEDDED_FOLDER = "game"
        const val KEY_FOLDER = "game_folder"
    }
}
