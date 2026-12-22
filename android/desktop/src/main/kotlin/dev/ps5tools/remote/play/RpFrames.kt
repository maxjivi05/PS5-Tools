package dev.ps5tools.remote.play

object RpFrames {
    init {
        System.loadLibrary("ps5tools_rp")
    }

    external fun nativeOpen(host: String, registKey: String, rpKey: String, width: Int, height: Int, fps: Int, kbps: Int, codec: Int, reason: Array<String?>): Long

    external fun nativePad(handle: Long, buttons: Int)

    external fun nativeFrame(handle: Long, timeoutMs: Int, size: IntArray, planes: Array<ByteArray?>): Boolean

    external fun nativeClose(handle: Long)

    fun picture(handle: Long, timeoutMs: Int): Picture? {
        val size = IntArray(5)
        val planes = arrayOfNulls<ByteArray>(3)
        if (!nativeFrame(handle, timeoutMs, size, planes)) return null
        val (y, u, v) = planes.mapIndexed { i, bytes -> YuvPlane(bytes ?: return null, size[2 + i], 1) }
        return YuvPicture.of(0, 0, size[0], size[1], y, u, v)
    }
}
