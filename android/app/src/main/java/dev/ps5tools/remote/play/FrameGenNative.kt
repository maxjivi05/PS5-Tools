package dev.ps5tools.remote.play

import android.view.Surface
import dev.ps5tools.remote.data.LosslessTools

fun interface ImportProgress {
    fun report(done: Int, total: Int): Boolean
}

object FrameGenNative {
    init {
        System.loadLibrary("ps5tools_fg")
    }

    external fun nativeOpen(width: Int, height: Int, shaders: String): Long

    external fun nativeInput(handle: Long): Surface?

    external fun nativeShow(handle: Long, surface: Surface): Boolean

    external fun nativeHide(handle: Long)

    external fun nativeTimed(handle: Long): Boolean

    external fun nativeNext(handle: Long, timeoutMs: Int, timing: LongArray, change: FloatArray): Int

    external fun nativeAccept(handle: Long)

    external fun nativeGenerate(handle: Long, phase: Float, timeoutNs: Long): Int

    external fun nativePresent(handle: Long, generated: Boolean, atNs: Long): Int

    external fun nativeClose(handle: Long)

    external fun nativeImport(file: String, shaders: String, progress: ImportProgress): Int

    external fun nativeModels(shaders: String): Int
}

object FrameGenTools : LosslessTools {
    private const val FAILED = -1

    override fun build(file: String, shaders: String, progress: (Int, Int) -> Boolean): Int = try {
        FrameGenNative.nativeImport(file, shaders, progress)
    } catch (_: LinkageError) {
        FAILED
    }

    override fun models(shaders: String): Int = try {
        FrameGenNative.nativeModels(shaders)
    } catch (_: LinkageError) {
        0
    }
}
