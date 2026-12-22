package dev.ps5tools.remote.play

object RpNative {
    init {
        System.loadLibrary("ps5tools_rp")
    }

    external fun nativePair(host: String, account: String, pin: Int, timeoutMs: Int): String

    external fun nativeWake(host: String, registKey: String): Int

    external fun nativeRest(host: String, registKey: String, rpKey: String): Int
}
