package dev.ps5tools.remote.play

object RpNative {
    init {
        System.loadLibrary("ps5tools_rp")
    }

    external fun nativePair(host: String, account: String, pin: Int, timeoutMs: Int): String

    external fun nativeWake(host: String, registKey: String): Int

    external fun nativeRest(host: String, registKey: String, rpKey: String): Int

    external fun nativeStreamOpen(
        host: String,
        registKey: String,
        rpKey: String,
        width: Int,
        height: Int,
        fps: Int,
        kbps: Int,
        codec: Int,
        mtu: Int,
        sound: Boolean,
        surface: android.view.Surface,
        listener: StreamListener,
        reason: Array<String?>,
    ): Long

    external fun nativeStreamPad(handle: Long, buttons: Int, lx: Int, ly: Int, rx: Int, ry: Int, l2: Int, r2: Int)

    external fun nativeStreamStats(handle: Long): IntArray

    external fun nativeStreamFeedback(handle: Long, levels: IntArray, triggers: ByteArray): Int

    external fun nativeStreamSurface(handle: Long, surface: android.view.Surface): Boolean

    external fun nativeStreamClose(handle: Long)
}

fun interface StreamListener {
    fun onState(state: Int, detail: String)
}
