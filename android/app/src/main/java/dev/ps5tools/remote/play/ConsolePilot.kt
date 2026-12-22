package dev.ps5tools.remote.play

import android.graphics.ImageFormat
import android.media.Image
import android.media.ImageReader
import android.os.Handler
import android.os.HandlerThread
import android.os.SystemClock
import dev.ps5tools.remote.data.ConsoleProbe
import dev.ps5tools.remote.data.JailbreakPort
import dev.ps5tools.remote.data.Loader
import dev.ps5tools.remote.data.Power
import dev.ps5tools.remote.data.RemotePlay
import dev.ps5tools.remote.data.RpKeys
import dev.ps5tools.remote.data.reachable
import java.util.concurrent.atomic.AtomicReference
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull

class ConsolePilot(
    private val host: String,
    private val httpPort: Int,
    private val keys: RpKeys,
    icon: ByteArray,
    private val askRest: suspend () -> Unit,
) : JailbreakPort {
    private val match = ScreenMatch(Png.decode(icon))
    private val wanted = AtomicReference<CompletableDeferred<Screen?>?>(null)
    private var thread: HandlerThread? = null
    private var reader: ImageReader? = null
    private var handle = 0L

    override suspend fun power(): Power = RemotePlay.power(RemotePlay.probe(host))

    override suspend fun toolsUp(): Boolean = ConsoleProbe.discover(host, httpPort, PORT_MS) != null

    override suspend fun loaderUp(): Boolean = withContext(Dispatchers.IO) { reachable(host, Loader.PORT) }

    override suspend fun wake() {
        RemotePlay.wake(host, keys)
    }

    override suspend fun rest(): Boolean = withContext(Dispatchers.IO) { RpNative.nativeRest(host, keys.registKey, keys.rpKey) == 0 }

    override suspend fun confirmRest() = askRest()

    override suspend fun connect(): String? {
        disconnect()
        return withContext(Dispatchers.IO) {
            val worker = HandlerThread("pilot").also { it.start() }
            thread = worker
            val frames = ImageReader.newInstance(WIDTH, HEIGHT, ImageFormat.YUV_420_888, FRAMES)
            reader = frames
            frames.setOnImageAvailableListener(::onFrame, Handler(worker.looper))
            val reason = arrayOfNulls<String>(1)
            handle = RpNative.nativeStreamOpen(
                host, keys.registKey, keys.rpKey, WIDTH, HEIGHT, FPS, KBPS, CODEC_H264, 0, false, frames.surface, StreamListener { _, _ -> }, reason,
            )
            if (handle == 0L) reason[0].orEmpty() else null
        }
    }

    override suspend fun press(button: Int, holdMs: Long) {
        pad(button)
        try {
            delay(holdMs)
        } finally {
            withContext(NonCancellable) { pad(0) }
        }
    }

    private suspend fun pad(buttons: Int) = withContext(Dispatchers.IO) {
        if (handle != 0L) RpNative.nativeStreamPad(handle, buttons, 0, 0, 0, 0, 0, 0)
    }

    override suspend fun screen(): Screen? {
        val next = CompletableDeferred<Screen?>()
        wanted.set(next)
        return withTimeoutOrNull(FRAME_MS) { next.await() }
    }

    override suspend fun disconnect() = withContext(Dispatchers.IO) {
        if (handle != 0L) RpNative.nativeStreamClose(handle)
        handle = 0L
        wanted.set(null)
        thread?.let {
            it.quitSafely()
            it.join()
        }
        thread = null
        reader?.close()
        reader = null
    }

    override suspend fun sleep(ms: Long) = delay(ms)

    override fun now(): Long = SystemClock.elapsedRealtime()

    private fun onFrame(source: ImageReader) {
        source.acquireLatestImage()?.use { image ->
            wanted.getAndSet(null)?.complete(match.read(picture(image)))
        }
    }

    private fun picture(image: Image): Picture {
        val crop = image.cropRect
        val (y, u, v) = image.planes.map { plane ->
            YuvPlane(ByteArray(plane.buffer.remaining()).also(plane.buffer::get), plane.rowStride, plane.pixelStride)
        }
        return YuvPicture.of(crop.left, crop.top, crop.width(), crop.height(), y, u, v)
    }

    private companion object {
        const val WIDTH = 1280
        const val HEIGHT = 720
        const val FPS = 60
        const val KBPS = 10_000
        const val CODEC_H264 = 1
        const val FRAMES = 3
        const val FRAME_MS = 2_000L
        const val PORT_MS = 2_000
    }
}
