package dev.ps5tools.remote.play

import dev.ps5tools.remote.data.ConsoleProbe
import dev.ps5tools.remote.data.JailbreakPort
import dev.ps5tools.remote.data.Loader
import dev.ps5tools.remote.data.Power
import dev.ps5tools.remote.data.RemotePlay
import dev.ps5tools.remote.data.RpKeys
import dev.ps5tools.remote.data.reachable
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext

abstract class ConsolePilot(
    protected val host: String,
    private val httpPort: Int,
    protected val keys: RpKeys,
    icon: ByteArray,
    private val askRest: suspend () -> Unit,
) : JailbreakPort {
    protected val match = ScreenMatch(Png.decode(icon))

    override suspend fun power(): Power = RemotePlay.power(RemotePlay.probe(host))

    override suspend fun toolsUp(): Boolean = ConsoleProbe.discover(host, httpPort, PORT_MS) != null

    override suspend fun loaderUp(): Boolean = withContext(Dispatchers.IO) { reachable(host, Loader.PORT) }

    override suspend fun wake() {
        RemotePlay.wake(host, keys)
    }

    override suspend fun rest(): Boolean = withContext(Dispatchers.IO) { RpNative.nativeRest(host, keys.registKey, keys.rpKey) == 0 }

    override suspend fun confirmRest() = askRest()

    override suspend fun press(button: Int, holdMs: Long) {
        hold(button)
        try {
            delay(holdMs)
        } finally {
            withContext(NonCancellable) { hold(0) }
        }
    }

    private suspend fun hold(buttons: Int) = withContext(Dispatchers.IO) { pad(buttons) }

    protected abstract fun pad(buttons: Int)

    override suspend fun sleep(ms: Long) = delay(ms)

    override fun now(): Long = System.nanoTime() / 1_000_000

    protected companion object {
        const val WIDTH = 1280
        const val HEIGHT = 720
        const val FPS = 60
        const val KBPS = 10_000
        const val CODEC_H264 = 1
        const val FRAME_MS = 2_000L
        private const val PORT_MS = 2_000
    }
}
