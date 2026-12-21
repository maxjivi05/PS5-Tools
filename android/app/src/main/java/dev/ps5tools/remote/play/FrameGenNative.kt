package dev.ps5tools.remote.play

import android.view.Surface

object FrameGenNative {
    init {
        System.loadLibrary("ps5tools_fg")
    }

    external fun nativeOpen(width: Int, height: Int): Long

    external fun nativeInput(handle: Long): Surface?

    external fun nativeShow(handle: Long, surface: Surface): Boolean

    external fun nativeHide(handle: Long)

    external fun nativeTimed(handle: Long): Boolean

    external fun nativeNext(handle: Long, timeoutMs: Int, timing: LongArray, change: FloatArray): Int

    external fun nativeAccept(handle: Long)

    external fun nativeGenerate(handle: Long, timeoutNs: Long): Int

    external fun nativePresent(handle: Long, generated: Boolean, atNs: Long): Int

    external fun nativeClose(handle: Long)
}
