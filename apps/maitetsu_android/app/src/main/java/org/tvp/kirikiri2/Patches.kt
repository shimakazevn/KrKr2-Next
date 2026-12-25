package org.tvp.kirikiri2

import android.content.Context
import android.util.Log
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicReference
import kotlin.concurrent.thread
import org.json.JSONObject

/**
 * The patches over the game data and the update of the translation. What counts, what is kept
 * and whether a download is right is decided in cpp/core/environ/PatchLayers.h, for iOS alike;
 * here is only what fetches. All functions may block, none throws but [download].
 */
object Patches {
    class Layer(json: JSONObject) {
        val kind: String = json.getString("kind")
        val there = json.getBoolean("there")
        val path: String = json.getString("path")
        val size = json.getLong("size")
        val version = json.getLong("version")
        val sha256: String = json.getString("sha256")
        val problem: String = json.getString("problem")
        val off = json.getBoolean("off")
        val agreed = json.getBoolean("agreed")
        val active = json.getBoolean("active")
        /** A patch of the user that waits for an answer: it can hold scripts. */
        val asks get() = there && !agreed && !off && problem.isEmpty()
    }

    class Status(json: JSONObject) {
        val key: String = json.optString("key")
        val canRestore = json.optBoolean("restore")
        val previous = json.optLong("previous")
        /** The highest first. */
        val layers = json.optJSONArray("layers")?.let { a -> (0 until a.length()).map { Layer(a.getJSONObject(it)) } }.orEmpty()
    }

    class Offer(val version: Long, val size: Long, val url: String, val changelog: String)

    /** Of the set of patches that the running game has; empty before. */
    @Volatile var running = ""

    private const val TAG = "krkr2"
    private const val STORE = "patches"
    private const val OPENED = "opened"
    private const val CHECKED = "checked"

    private fun ask(command: String, vararg lines: Any): JSONObject =
        JSONObject(EngineHost.patches(command, lines.joinToString("\n").toByteArray()).toString(Charsets.UTF_8))

    /** Which game it is. Remembered, so that the page of patches knows it without the game. */
    fun open(context: Context, game: File, container: File?, packagedAt: Long, packagedSize: Long, user: List<File>): Status {
        val lines = listOf(game.path, context.cacheDir.path, container?.path.orEmpty(), packagedAt, packagedSize,
            BuildConfig.VERSION_CODE, BuildConfig.PATCH_MANIFEST_URL) + user.map { it.path }
        val text = lines.joinToString("\n")
        context.getSharedPreferences(STORE, Context.MODE_PRIVATE).edit().putString(OPENED, text).apply()
        return Status(ask("open", text))
    }

    /** The game that was opened last, null when there was none. */
    fun openLast(context: Context): Status? =
        context.getSharedPreferences(STORE, Context.MODE_PRIVATE).getString(OPENED, null)?.let { Status(ask("open", it)) }

    fun scan() = Status(ask("scan"))
    /** For the log: which layers there are and which of them count, no names. */
    fun told(s: Status) = s.layers.joinToString(" ") { "${it.kind}=${if (it.active) "on" else if (!it.there) "absent" else it.problem.ifEmpty { "off" }.replace(' ', '_')}" }
    fun turn(kind: String, on: Boolean) = Status(ask(if (on) "on" else "off", kind))
    fun agree(layer: Layer) = Status(ask("agree", layer.sha256))
    fun skip(offer: Offer) = Status(ask("skip", offer.version))
    fun restore() = Status(ask("restore"))
    /** Takes a newer published patch that the user has put into one of [folders] by hand. */
    fun adopt(folders: List<File>) { ask("adopt", *folders.map { it.path }.toTypedArray()) }

    /** How the last look for an update ended: "", "offer", "none", "skipped", "needsapp", "invalid", "offline". */
    fun checked(context: Context): String = context.getSharedPreferences(STORE, Context.MODE_PRIVATE).getString(CHECKED, "").orEmpty()

    /** The published patch when there is a newer one. Never longer than [seconds], whatever the net does. */
    fun check(context: Context, seconds: Long = 5): Offer? {
        val answer = AtomicReference<String?>(null)
        val done = CountDownLatch(1)
        thread(isDaemon = true) {
            try {
                answer.set(connect(BuildConfig.PATCH_MANIFEST_URL, 0, 3000).use { http ->
                    if (http.code != 200) throw IOException("HTTP ${http.code}")
                    http.stream.readBytes(65536)
                })
            } catch (e: Exception) { // without the net, or without the right to use it
                Log.i(TAG, "no update check: ${e.javaClass.simpleName}")
            }
            done.countDown()
        }
        done.await(seconds, TimeUnit.SECONDS)
        val json = answer.get()?.let { ask("offer", it) }
        val status = json?.optString("status") ?: "offline"
        context.getSharedPreferences(STORE, Context.MODE_PRIVATE).edit().putString(CHECKED, status).apply()
        if (json == null || status != "offer") return null
        return Offer(json.getLong("version"), json.getLong("size"), json.getString("url"), json.getString("changelog"))
    }

    /**
     * Downloads what [check] has offered, going on with a download that was broken off. The patch
     * of before stays in use until the new one is whole and right. [progress] gets the bytes so
     * far and returns false to stop; then this returns false, too.
     */
    fun download(offer: Offer, progress: (Long) -> Boolean): Boolean {
        val place = ask("begin")
        val from = place.optLong("from")
        val part = File(place.optString("path").ifEmpty { throw IOException("no place") })
        if (from < offer.size) {
            connect(offer.url, from, 15000).use { http ->
                if (http.code != 200 && http.code != 206) throw IOException("HTTP ${http.code}")
                RandomAccessFile(part, "rw").use { out ->
                    if (http.code == 200) out.setLength(0) // the server sends all of it
                    out.seek(out.length())
                    val buffer = ByteArray(1 shl 16)
                    while (true) {
                        val n = http.stream.read(buffer)
                        if (n < 0) break
                        if (out.filePointer + n > offer.size) throw IOException("file is too large")
                        out.write(buffer, 0, n)
                        if (!progress(out.filePointer)) return false
                    }
                    out.fd.sync()
                }
            }
        }
        val wrong = ask("finish").optString("error")
        if (wrong.isNotEmpty()) throw IOException(wrong)
        return true
    }

    private class Http(private val connection: HttpURLConnection) : AutoCloseable {
        val code = connection.responseCode
        val stream get() = connection.inputStream
        override fun close() = connection.disconnect()
    }

    private fun connect(address: String, from: Long, timeout: Int): Http {
        val url = URL(address)
        if (url.protocol != "https" && !BuildConfig.TEST_SERVER) throw IOException("not https")
        val c = url.openConnection() as HttpURLConnection // goes along to other https addresses, not to http
        c.connectTimeout = 4000
        c.readTimeout = timeout
        c.setRequestProperty("User-Agent", "MaitetsuApp")
        c.setRequestProperty("Accept-Encoding", "identity")
        if (from > 0) c.setRequestProperty("Range", "bytes=$from-")
        return Http(c)
    }

    private fun java.io.InputStream.readBytes(limit: Int): String {
        val buffer = ByteArray(limit)
        var n = 0
        while (n < limit) {
            val r = read(buffer, n, limit - n)
            if (r < 0) return String(buffer, 0, n, Charsets.UTF_8)
            n += r
        }
        throw IOException("answer is too long")
    }
}
