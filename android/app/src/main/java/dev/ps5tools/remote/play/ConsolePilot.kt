package dev.ps5tools.remote.play

import android.graphics.BitmapFactory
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
    private val match = ScreenMatch(decode(icon))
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
            wanted.getAndSet(null)?.complete(match.read(YuvPicture.of(image)))
        }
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

        fun decode(png: ByteArray): Picture {
            val bitmap = BitmapFactory.decodeByteArray(png, 0, png.size)
            val rgb = IntArray(bitmap.width * bitmap.height)
            bitmap.getPixels(rgb, 0, bitmap.width, 0, 0, bitmap.width, bitmap.height)
            return Picture(bitmap.width, bitmap.height, rgb)
        }
    }
}

class YuvPlane(val bytes: ByteArray, val rowStride: Int, val pixelStride: Int) {
    fun at(x: Int, y: Int): Int = bytes[y * rowStride + x * pixelStride].toInt() and 0xff
}

object YuvPicture {
    fun of(image: Image): Picture {
        val crop = image.cropRect
        val (y, u, v) = image.planes.map { plane ->
            YuvPlane(ByteArray(plane.buffer.remaining()).also(plane.buffer::get), plane.rowStride, plane.pixelStride)
        }
        return of(crop.left, crop.top, crop.width(), crop.height(), y, u, v)
    }

    fun of(left: Int, top: Int, width: Int, height: Int, y: YuvPlane, u: YuvPlane, v: YuvPlane): Picture {
        val rgb = IntArray(width * height)
        for (row in 0 until height) for (column in 0 until width) {
            val px = left + column
            val py = top + row
            val l = 298 * (y.at(px, py) - 16)
            val cb = u.at(px / 2, py / 2) - 128
            val cr = v.at(px / 2, py / 2) - 128
            val r = (l + 459 * cr + 128 shr 8).coerceIn(0, 255)
            val g = (l - 55 * cb - 136 * cr + 128 shr 8).coerceIn(0, 255)
            val b = (l + 541 * cb + 128 shr 8).coerceIn(0, 255)
            rgb[row * width + column] = r shl 16 or (g shl 8) or b
        }
        return Picture(width, height, rgb)
    }
}
