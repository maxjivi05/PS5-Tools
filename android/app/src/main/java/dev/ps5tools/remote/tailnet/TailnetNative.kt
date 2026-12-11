package dev.ps5tools.remote.tailnet

internal object TailnetNative {
    init {
        System.loadLibrary("ps5tools_tailnet")
    }

    fun interface EventSink {
        fun onEvent(type: Int, state: Int, err: Int, text: ByteArray)
    }

    @JvmStatic
    external fun nativeStart(stateDir: String, hostname: String?, controlUrl: String, authKey: String?, sink: EventSink): Int

    @JvmStatic
    external fun nativeStop()

    @JvmStatic
    external fun nativeReauth(): Int

    @JvmStatic
    external fun nativePause()

    @JvmStatic
    external fun nativeResume()

    @JvmStatic
    external fun nativeMap(proto: Int, peerIp: Int, peerPort: Int, wantPort: Int): Int

    @JvmStatic
    external fun nativeUnmap(proto: Int, localPort: Int)

    @JvmStatic
    external fun nativeStatus(): ByteArray?
}
