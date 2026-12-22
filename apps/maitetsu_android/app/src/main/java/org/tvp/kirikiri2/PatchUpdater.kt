package org.tvp.kirikiri2

import android.util.Log
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile
import java.net.HttpURLConnection
import java.net.URL
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.MessageDigest
import org.json.JSONException
import org.json.JSONObject

/**
 * Keeps patch3.xp3, the translation, up to date. mobile/asset_pack/release_patch.py
 * makes the files: every patch ends with a stamp holding its version and size, so a
 * patch is recognised wherever it comes from, and one that was cut off is not.
 *
 * All functions except the constructor may block.
 */
class PatchUpdater(private val folder: File, private val packaged: Slice?) {
    /** A file, or a part of one. */
    class Slice(val file: File, val offset: Long, val size: Long)

    class Release(val version: Int, val name: String, val size: Long, val sha256: String)

    private val installed = File(folder, NAME)
    private val partial = File(folder, "$NAME.part")

    /**
     * Installs a newer patch that was put into one of [places] by hand, and drops an
     * installed one that the game data has overtaken. A patch without a stamp was
     * put there on purpose and stays.
     */
    fun settle(places: List<File>) {
        if (foreign()) return
        val inPackage = packaged?.let { versionOf(it) } ?: 0
        val own = if (installed.isFile) versionOf(installed) else 0
        val found = places.flatMap { it.listFiles { f -> f.isFile && MANUAL.matches(f.name) }.orEmpty().toList() }
            .map { it to versionOf(it) }.maxByOrNull { it.second }
        if (found != null && found.second > maxOf(inPackage, own)) {
            Log.i(TAG, "installing patch ${found.second} from ${found.first}")
            install(found.first)
        } else if (own in 1 until inPackage) {
            Log.i(TAG, "patch $own is older than the packaged $inPackage")
            installed.delete()
        }
    }

    /**
     * Whether the installed patch is not one of ours, such as the patch of a PC game
     * in a folder shared with an emulator. Such a file must never be replaced.
     */
    private fun foreign() = installed.isFile && versionOf(installed) == 0

    /** The version the game would use now; 0 when it is unknown. */
    fun current(): Int = if (installed.isFile) versionOf(installed) else packaged?.let { versionOf(it) } ?: 0

    /** The published patch when it is newer than the current one. */
    fun findUpdate(): Release? = if (foreign()) null else try {
        val text = connect(BuildConfig.PATCH_URL + "patch3.json", 0).use { http ->
            if (http.code != 200) throw IOException("HTTP ${http.code}")
            http.stream.readBytes(65536).toString(Charsets.UTF_8)
        }
        val json = JSONObject(text)
        val release = Release(json.getInt("version"), json.getString("file"), json.getLong("size"),
            json.getString("sha256").lowercase())
        if (!RELEASED.matches(release.name) || release.size !in STAMP..MAX_SIZE) throw IOException("bad manifest")
        release.takeIf { it.version > current() }
    } catch (e: IOException) {
        Log.i(TAG, "no update check: $e")
        null
    } catch (e: JSONException) {
        Log.w(TAG, "bad manifest", e)
        null
    }

    /**
     * Downloads and installs [release], going on with a download that was broken off.
     * The old patch stays in use until the new one is complete and verified.
     * [progress] gets the bytes so far and returns false to stop.
     */
    fun download(release: Release, progress: (Long) -> Boolean): Boolean {
        val marker = File(folder, "$NAME.part.sha256")
        if (!marker.isFile || marker.readText() != release.sha256 || partial.length() > release.size) partial.delete()
        marker.writeText(release.sha256)
        if (partial.length() < release.size) {
            connect(BuildConfig.PATCH_URL + release.name, partial.length()).use { http ->
                if (http.code != 200 && http.code != 206) throw IOException("HTTP ${http.code}")
                RandomAccessFile(partial, "rw").use { out ->
                    if (http.code == 200) out.setLength(0) // the server sends all of it
                    out.seek(out.length())
                    val buffer = ByteArray(1 shl 16)
                    while (true) {
                        val n = http.stream.read(buffer)
                        if (n < 0) break
                        if (out.filePointer + n > release.size) throw IOException("file is too large")
                        out.write(buffer, 0, n)
                        if (!progress(out.filePointer)) return false
                    }
                    out.fd.sync()
                }
            }
        }
        if (partial.length() < release.size) throw IOException("connection ended early")
        if (sha256(partial) != release.sha256 || versionOf(partial) != release.version) {
            partial.delete()
            throw IOException("file is damaged")
        }
        install(partial)
        marker.delete()
        return true
    }

    private fun install(from: File) {
        if (foreign()) throw IOException("$installed is not ours")
        if (from.renameTo(installed)) return
        // Another volume.
        val copy = File(folder, "$NAME.new")
        from.copyTo(copy, overwrite = true)
        if (!copy.renameTo(installed)) throw IOException("cannot replace $installed")
        from.delete()
    }

    private class Http(private val connection: HttpURLConnection) : AutoCloseable {
        val code = connection.responseCode
        val stream get() = connection.inputStream
        override fun close() = connection.disconnect()
    }

    private fun connect(url: String, from: Long): Http {
        val c = URL(url).openConnection() as HttpURLConnection
        c.connectTimeout = 4000
        c.readTimeout = 15000
        c.setRequestProperty("User-Agent", "MaitetsuApp")
        c.setRequestProperty("Accept-Encoding", "identity")
        if (from > 0) c.setRequestProperty("Range", "bytes=$from-")
        return Http(c)
    }

    private fun java.io.InputStream.readBytes(limit: Int): ByteArray {
        val buffer = ByteArray(limit)
        var n = 0
        while (n < limit) {
            val r = read(buffer, n, limit - n)
            if (r < 0) return buffer.copyOf(n)
            n += r
        }
        throw IOException("answer is too long")
    }

    companion object {
        const val NAME = "patch3.xp3"
        private const val TAG = "krkr2"
        private const val STAMP = 24L
        private const val MAX_SIZE = 1L shl 30
        // Browsers number the copies: "patch3 (1).xp3".
        private val MANUAL = Regex("""patch3([ _(-].*)?\.xp3""", RegexOption.IGNORE_CASE)
        private val RELEASED = Regex("""patch3_\d+\.xp3""")

        fun versionOf(file: File) = versionOf(Slice(file, 0, file.length()))

        /** "MTSUPAT1", u32 version, u32 zero, u64 size with the stamp; 0 without a valid one. */
        fun versionOf(slice: Slice): Int = try {
            if (slice.size < STAMP) 0
            else RandomAccessFile(slice.file, "r").use { f ->
                val b = ByteArray(STAMP.toInt())
                f.seek(slice.offset + slice.size - STAMP)
                f.readFully(b)
                val n = ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN)
                val valid = String(b, 0, 8, Charsets.US_ASCII) == "MTSUPAT1" && n.getLong(16) == slice.size
                if (valid) maxOf(0, n.getInt(8)) else 0
            }
        } catch (e: IOException) {
            0
        }

        private fun sha256(file: File): String {
            val digest = MessageDigest.getInstance("SHA-256")
            file.inputStream().use { input ->
                val buffer = ByteArray(1 shl 16)
                while (true) {
                    val n = input.read(buffer)
                    if (n < 0) break
                    digest.update(buffer, 0, n)
                }
            }
            return digest.digest().joinToString("") { "%02x".format(it) }
        }
    }
}
