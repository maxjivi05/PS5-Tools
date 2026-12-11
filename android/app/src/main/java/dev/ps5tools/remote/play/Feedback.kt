package dev.ps5tools.remote.play

import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.hardware.usb.UsbConstants
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbManager
import android.os.Build
import android.os.CombinedVibration
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager
import android.view.InputDevice
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import kotlin.math.abs

data class Rumble(val left: Int = 0, val right: Int = 0) {
    val off: Boolean get() = left <= 0 && right <= 0
    val peak: Int get() = maxOf(left, right)
}

object FeedbackMix {
    const val PHONE = -1
    const val EFFECT = 10
    const val TRIGGER_BYTES = 2 + 2 * EFFECT
    const val REPORT_SIZE = 48
    const val KEEP_MS = 120L
    const val REFRESH_MS = 80L
    const val STEP = 8
    const val ON_OFF_THRESHOLD = 64
    const val SONY = 0x054c
    val DUALSENSE = setOf(0x0ce6, 0x0df2)
    private const val CLEAR = 0x05
    private const val REPORT_ID = 0x02
    private const val RIGHT_TRIGGER = 11
    private const val LEFT_TRIGGER = 22
    private const val TRIGGER_FLAGS = 0x04 or 0x08
    private const val POWER_FLAG = 0x40

    fun mix(levels: IntArray): Rumble = Rumble(
        maxOf(levels[0], levels[2]).coerceIn(0, 255),
        maxOf(levels[1], levels[3]).coerceIn(0, 255),
    )

    fun due(last: Rumble, next: Rumble, sinceMs: Long): Boolean = when {
        next.off -> !last.off
        last.off -> true
        abs(next.left - last.left) >= STEP || abs(next.right - last.right) >= STEP -> true
        else -> sinceMs >= REFRESH_MS
    }

    fun amplitude(level: Int, control: Boolean): Int = when {
        level <= 0 -> 0
        control -> level.coerceIn(1, 255)
        level >= ON_OFF_THRESHOLD -> VibrationEffect.DEFAULT_AMPLITUDE
        else -> 0
    }

    fun isDualSense(vendor: Int, product: Int): Boolean = vendor == SONY && product in DUALSENSE

    fun clearTriggers(): ByteArray = ByteArray(TRIGGER_BYTES).also {
        it[0] = CLEAR.toByte()
        it[1] = CLEAR.toByte()
    }

    fun triggerReport(t: ByteArray): ByteArray {
        val r = ByteArray(REPORT_SIZE)
        r[0] = REPORT_ID.toByte()
        r[1] = TRIGGER_FLAGS.toByte()
        r[2] = POWER_FLAG.toByte()
        r[RIGHT_TRIGGER] = t[1]
        t.copyInto(r, RIGHT_TRIGGER + 1, 2 + EFFECT, 2 + 2 * EFFECT)
        r[LEFT_TRIGGER] = t[0]
        t.copyInto(r, LEFT_TRIGGER + 1, 2, 2 + EFFECT)
        return r
    }
}

class FeedbackOutput(private val context: Context) {
    @Volatile var device: Int = FeedbackMix.PHONE
    private var target = FeedbackMix.PHONE
    private var last = Rumble()
    private var lastAt = 0L
    private var trigSeq = 0
    private val usb = DualSenseUsb(context)

    fun prepare() = usb.request()

    @Synchronized
    fun rumble(next: Rumble, now: Long) {
        val dev = device
        if (dev != target) {
            cancel(target)
            target = dev
            last = Rumble()
        }
        if (!FeedbackMix.due(last, next, now - lastAt)) return
        last = next
        lastAt = now
        if (next.off) cancel(dev) else runCatching { vibrate(dev, next) }
    }

    @Synchronized
    fun triggers(seq: Int, bytes: ByteArray) {
        if (seq == trigSeq) return
        trigSeq = seq
        usb.send(FeedbackMix.triggerReport(bytes))
    }

    @Synchronized
    fun stop() {
        cancel(target)
        last = Rumble()
        trigSeq = 0
        usb.reset()
    }

    fun release() {
        stop()
        usb.release()
    }

    private fun phone(): Vibrator? = if (Build.VERSION.SDK_INT >= 31) context.getSystemService(VibratorManager::class.java)?.defaultVibrator
    else @Suppress("DEPRECATION") (context.getSystemService(Context.VIBRATOR_SERVICE) as? Vibrator)

    private fun oneShot(level: Int, control: Boolean): VibrationEffect? =
        FeedbackMix.amplitude(level, control).takeIf { it != 0 }?.let { VibrationEffect.createOneShot(FeedbackMix.KEEP_MS, it) }

    private fun single(v: Vibrator, level: Int) {
        if (!v.hasVibrator()) return
        oneShot(level, v.hasAmplitudeControl())?.let(v::vibrate) ?: v.cancel()
    }

    private fun vibrate(dev: Int, r: Rumble) {
        if (dev == FeedbackMix.PHONE) {
            phone()?.let { single(it, r.peak) }
            return
        }
        val input = InputDevice.getDevice(dev) ?: return
        if (Build.VERSION.SDK_INT < 31) {
            @Suppress("DEPRECATION") single(input.vibrator, r.peak)
            return
        }
        val manager = input.vibratorManager
        val ids = manager.vibratorIds.sorted()
        when {
            ids.isEmpty() -> return
            ids.size == 1 -> {
                val effect = oneShot(r.peak, manager.getVibrator(ids[0]).hasAmplitudeControl())
                if (effect == null) manager.cancel() else manager.vibrate(CombinedVibration.createParallel(effect))
            }
            else -> {
                val combined = CombinedVibration.startParallel()
                var any = false
                listOf(ids[0] to r.left, ids[1] to r.right).forEach { (id, level) ->
                    oneShot(level, manager.getVibrator(id).hasAmplitudeControl())?.let {
                        combined.addVibrator(id, it)
                        any = true
                    }
                }
                if (any) manager.vibrate(combined.combine()) else manager.cancel()
            }
        }
    }

    private fun cancel(dev: Int) {
        runCatching {
            if (dev == FeedbackMix.PHONE) phone()?.cancel()
            else InputDevice.getDevice(dev)?.let {
                if (Build.VERSION.SDK_INT >= 31) it.vibratorManager.cancel() else @Suppress("DEPRECATION") it.vibrator.cancel()
            }
        }
    }
}

class DualSenseUsb(private val context: Context) {
    private val manager: UsbManager? = context.getSystemService(UsbManager::class.java)
    private val worker: ExecutorService = Executors.newSingleThreadExecutor { Thread(it, "dualsense-usb").apply { isDaemon = true } }
    private var connection: UsbDeviceConnection? = null
    private var iface = 0
    private var recipient = TO_INTERFACE
    private var dirty = false

    fun request() {
        val m = manager ?: return
        val d = runCatching { find(m) }.getOrNull() ?: return
        if (asked || m.hasPermission(d)) return
        asked = true
        val flags = if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0
        val intent = PendingIntent.getBroadcast(context, 0, Intent(ACTION).setPackage(context.packageName), flags)
        runCatching { m.requestPermission(d, intent) }
    }

    fun send(report: ByteArray) {
        runCatching { worker.execute { if (write(report)) dirty = true } }
    }

    fun reset() {
        runCatching {
            worker.execute {
                if (dirty) write(FeedbackMix.triggerReport(FeedbackMix.clearTriggers()))
                dirty = false
                drop()
            }
        }
    }

    fun release() = worker.shutdown()

    private fun find(m: UsbManager): UsbDevice? = m.deviceList.values.firstOrNull { FeedbackMix.isDualSense(it.vendorId, it.productId) }

    private fun open(): UsbDeviceConnection? {
        connection?.let { return it }
        val m = manager ?: return null
        val d = find(m) ?: return null
        if (!m.hasPermission(d)) return null
        val hid = (0 until d.interfaceCount).map(d::getInterface).firstOrNull { it.interfaceClass == UsbConstants.USB_CLASS_HID } ?: return null
        iface = hid.id
        recipient = TO_INTERFACE
        connection = m.openDevice(d)
        return connection
    }

    private fun write(report: ByteArray): Boolean = runCatching {
        val c = open() ?: return@runCatching false
        if (transfer(c, report)) return@runCatching true
        if (recipient == TO_INTERFACE) {
            recipient = TO_DEVICE
            if (transfer(c, report)) return@runCatching true
        }
        drop()
        false
    }.getOrDefault(false)

    private fun transfer(c: UsbDeviceConnection, report: ByteArray): Boolean =
        c.controlTransfer(recipient, SET_REPORT, OUTPUT_REPORT or report[0].toInt(), iface, report, report.size, TIMEOUT_MS) >= 0

    private fun drop() {
        connection?.close()
        connection = null
    }

    private companion object {
        const val ACTION = "dev.ps5tools.remote.USB_PERMISSION"
        const val TO_INTERFACE = 0x21
        const val TO_DEVICE = 0x20
        const val SET_REPORT = 0x09
        const val OUTPUT_REPORT = 0x0200
        const val TIMEOUT_MS = 100
        @Volatile var asked = false
    }
}
