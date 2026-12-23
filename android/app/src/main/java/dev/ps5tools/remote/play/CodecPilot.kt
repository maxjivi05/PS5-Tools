package dev.ps5tools.remote.play

import android.graphics.ImageFormat
import android.media.Image
import android.media.ImageReader
import android.os.Handler
import android.os.HandlerThread
import android.util.Log
import dev.ps5tools.remote.data.RpKeys
import java.util.concurrent.atomic.AtomicReference
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull

class CodecPilot(host: String, httpPort: Int, keys: RpKeys, icon: ByteArray, askRest: suspend () -> Unit) : ConsolePilot(host, httpPort, keys, icon, askRest) {
    private val wanted = AtomicReference<CompletableDeferred<Screen?>?>(null)
    private var thread: HandlerThread? = null
    private var reader: ImageReader? = null
    private var handle = 0L

    override suspend fun connect(): String? {
        disconnect()
        return withContext(Dispatchers.IO) {
            val worker = HandlerThread("pilot").also { it.start() }
            thread = worker
            val frames = ImageReader.newInstance(WIDTH, HEIGHT, ImageFormat.YUV_420_888, FRAMES)
            reader = frames
            frames.setOnImageAvailableListener(::onFrame, Handler(worker.looper))
            val reason = arrayOfNulls<String>(1)
            handle = RpPlayer.nativeStreamOpen(
                host, keys.registKey, keys.rpKey, WIDTH, HEIGHT, FPS, KBPS, CODEC_H264, 0, false, frames.surface, StreamListener { _, _ -> }, reason,
            )
            if (handle == 0L) reason[0].orEmpty() else null
        }
    }

    override fun pad(buttons: Int) {
        if (handle != 0L) RpPlayer.nativeStreamPad(handle, buttons, 0, 0, 0, 0, 0, 0)
    }

    override suspend fun screen(): Screen? {
        val next = CompletableDeferred<Screen?>()
        wanted.set(next)
        return withTimeoutOrNull(FRAME_MS) { next.await() }
    }

    override suspend fun disconnect() = withContext(Dispatchers.IO) {
        if (handle != 0L) RpPlayer.nativeStreamClose(handle)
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

    private fun onFrame(source: ImageReader) {
        source.acquireLatestImage()?.use { image ->
            wanted.getAndSet(null)?.complete(runCatching { match.read(picture(image)) }.onFailure { Log.w("pilot", it) }.getOrNull())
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
        const val FRAMES = 3
    }
}
