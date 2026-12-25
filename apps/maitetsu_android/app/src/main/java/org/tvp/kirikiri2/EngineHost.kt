package org.tvp.kirikiri2

import android.content.Context
import android.view.Surface

/** The engine, see platforms/android/cpp/game_host_jni.cpp. All calls belong to the main thread. */
object EngineHost {
    const val STARTING = 1
    const val RUNNING = 2
    const val FAILED = 3

    const val POINTER_DOWN = 1
    const val POINTER_MOVE = 2
    const val POINTER_UP = 3
    const val BACK = 8

    init {
        System.loadLibrary("engine_api")
    }

    /** Starts opening the game in the background; false when that is impossible. */
    external fun open(context: Context, gamePath: String, writablePath: String, cachePath: String,
                      width: Int, height: Int): Boolean
    /** Makes a part of the container file readable as path. */
    external fun embed(path: String, container: String, offset: Long, size: Long)
    /** A command to PatchLayers.h with what goes with it in lines; an answer in JSON. May block. */
    external fun patches(command: String, argument: ByteArray): ByteArray
    /** Lays the patches that count over the game, before open(); the folder for what is kept of this set of them. */
    external fun mountPatches(): ByteArray
    external fun startupState(): Int
    /** Runs one frame on the engine's thread; false once the game has ended. */
    external fun tick(deltaMs: Int): Boolean
    external fun frameRendered(): Boolean
    external fun setPaused(paused: Boolean)
    /** How often a second tick() comes: so soon each frame has to be ready. */
    external fun setFrameRate(framesPerSecond: Int)
    /** The number that comes back takes this surface away again, and no other one. */
    external fun setSurface(surface: Surface, width: Int, height: Int): Long
    external fun dropSurface(number: Long)
    external fun input(type: Int, pointer: Int, x: Float, y: Float, dx: Float, dy: Float, timeMicros: Long)
    /** Whether the game wants to close since the last call; it goes on until confirmClose(). */
    external fun takeCloseRequest(): Boolean
    /** Game controllers, see engine_set_gamepad() in engine_api.h. */
    external fun setGamepad(id: Int, buttons: Int, axes: FloatArray)
    external fun removeGamepad(id: Int)
    external fun releaseGamepads()
    external fun setGamepadButtons(codes: IntArray)
    external fun takeGamepadMenu(): Boolean
    external fun confirmClose()
    /** The path of a picture that the game just saved, in UTF-8, once; null when there is none. */
    external fun takeSavedPicture(): ByteArray?
    external fun lastError(): String
}
