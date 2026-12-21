package dev.ps5tools.remote.play

import android.content.Context
import android.content.pm.PackageManager
import android.hardware.display.DisplayManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.PowerManager
import android.os.Process
import android.util.Log
import android.view.Choreographer
import android.view.Surface
import java.util.concurrent.locks.LockSupport
import kotlin.concurrent.thread

class FrameGenerator(
    private val context: Context,
    private val surface: Surface,
    private val displayId: Int,
    private val width: Int,
    private val height: Int,
    streamFps: Int,
    target: Int,
    private val shaders: String,
    private val sendVideoTo: (Surface) -> Boolean,
    private val onStopped: () -> Unit,
) {
    private val pacer = FrameGenPacer(SECOND_NS / streamFps, target)
    private val guard = FrameGenGuard()
    private val main = Handler(Looper.getMainLooper())
    private var worker: Thread? = null
    private var handle = 0L

    @Volatile private var halted = false

    @Volatile private var restore = false

    @Volatile private var direct = true

    @Volatile private var refreshNs = 0L

    @Volatile private var vsyncNs = 0L

    fun start() {
        worker = thread(name = "rp-framegen") { run() }
    }

    fun halt(restore: Boolean): Boolean {
        this.restore = restore
        halted = true
        worker?.join()
        return !restore || direct
    }

    fun release() {
        if (handle != 0L) FrameGenNative.nativeClose(handle)
        handle = 0L
    }

    private fun run() {
        Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_DISPLAY)
        handle = try {
            FrameGenNative.nativeOpen(width, height, shaders)
        } catch (_: LinkageError) {
            0L
        }
        val input = if (handle != 0L) FrameGenNative.nativeInput(handle) else null
        if (halted) return
        if (input == null || !sendVideoTo(input)) return stopped(FrameGenStop.UNSUPPORTED)
        val reason = if (takeScreen()) watched { play() } else FrameGenStop.UNSUPPORTED
        FrameGenNative.nativeHide(handle)
        if (halted && !restore) return
        direct = sendVideoTo(surface)
        if (!halted) stopped(reason)
    }

    private fun stopped(reason: FrameGenStop?) {
        Log.i(TAG, "stopped: $reason, direct video: $direct")
        onStopped()
    }

    private fun takeScreen(): Boolean {
        repeat(SCREEN_TRIES) {
            if (halted) return false
            if (FrameGenNative.nativeShow(handle, surface)) return true
            FrameGenNative.nativeHide(handle)
            Thread.sleep(SCREEN_RETRY_MS)
        }
        return false
    }

    private fun play(): FrameGenStop? {
        val engine = NativeEngine(handle)
        val loop = FrameGenLoop(engine, pacer, guard, SystemClock)
        while (!halted) {
            pacer.display(refreshNs, vsyncNs)
            loop.step()?.let { return it }
        }
        return null
    }

    private fun watched(play: () -> FrameGenStop?): FrameGenStop? {
        val power = context.getSystemService(PowerManager::class.java)
        val screens = context.getSystemService(DisplayManager::class.java)
        val heat = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) PowerManager.OnThermalStatusChangedListener { guard.heat = it } else null
        val sample = object : Runnable {
            override fun run() {
                screens.getDisplay(displayId)?.refreshRate?.takeIf { it > 1f }?.let { refreshNs = (SECOND_NS / it.toDouble()).toLong() }
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                    Choreographer.getInstance().postVsyncCallback { vsyncNs = it.preferredFrameTimeline.expectedPresentationTimeNanos }
                } else {
                    Choreographer.getInstance().postFrameCallback { vsyncNs = it }
                }
                main.postDelayed(this, SAMPLE_MS)
            }
        }
        main.post(sample)
        if (heat != null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) power.addThermalStatusListener(heat)
        try {
            return play()
        } finally {
            main.removeCallbacks(sample)
            if (heat != null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) power.removeThermalStatusListener(heat)
        }
    }

    private object SystemClock : FrameGenClock {
        override fun now(): Long = System.nanoTime()

        override fun sleep(ns: Long) {
            if (ns > 0) LockSupport.parkNanos(ns)
        }
    }

    private class NativeEngine(private val handle: Long) : FrameGenEngine {
        override val timed = FrameGenNative.nativeTimed(handle)

        override fun next(timeoutMs: Int, timing: LongArray, change: FloatArray) = FrameGenNative.nativeNext(handle, timeoutMs, timing, change)

        override fun accept() = FrameGenNative.nativeAccept(handle)

        override fun generate(phase: Float, timeoutNs: Long) = FrameGenNative.nativeGenerate(handle, phase, timeoutNs)

        override fun present(generated: Boolean, atNs: Long) = FrameGenNative.nativePresent(handle, generated, atNs)
    }

    companion object {
        private const val TAG = "ps5t-framegen"
        private const val SECOND_NS = 1_000_000_000L
        private const val SAMPLE_MS = 500L
        private const val SCREEN_TRIES = 5
        private const val SCREEN_RETRY_MS = 20L
        private const val VULKAN_1_3 = 0x403000

        fun supported(context: Context): Boolean =
            context.packageManager.hasSystemFeature(PackageManager.FEATURE_VULKAN_HARDWARE_VERSION, VULKAN_1_3)
    }
}
