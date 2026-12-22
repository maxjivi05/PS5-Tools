package dev.ps5tools.remote.play

import dev.ps5tools.remote.data.RpKeys
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

class FramePilot(host: String, httpPort: Int, keys: RpKeys, icon: ByteArray, askRest: suspend () -> Unit) : ConsolePilot(host, httpPort, keys, icon, askRest) {
    private var handle = 0L

    override suspend fun connect(): String? {
        disconnect()
        return withContext(Dispatchers.IO) {
            val reason = arrayOfNulls<String>(1)
            handle = RpFrames.nativeOpen(host, keys.registKey, keys.rpKey, WIDTH, HEIGHT, FPS, KBPS, CODEC_H264, reason)
            if (handle == 0L) reason[0].orEmpty() else null
        }
    }

    override fun pad(buttons: Int) {
        if (handle != 0L) RpFrames.nativePad(handle, buttons)
    }

    override suspend fun screen(): Screen? = withContext(Dispatchers.IO) {
        if (handle == 0L) null else RpFrames.picture(handle, FRAME_MS.toInt())?.let(match::read)
    }

    override suspend fun disconnect() = withContext(Dispatchers.IO) {
        if (handle != 0L) RpFrames.nativeClose(handle)
        handle = 0L
    }
}
