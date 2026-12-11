package dev.ps5tools.remote.play

import android.content.Context
import android.net.Uri
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.Parcel
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager
import android.provider.Settings
import android.util.Log
import android.view.InputDevice
import android.view.KeyEvent
import java.util.EnumMap
import java.util.EnumSet
import java.util.concurrent.Executor
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.ThreadPoolExecutor
import java.util.concurrent.TimeUnit
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.dp
import org.json.JSONObject

enum class AirTrigger(val keyCode: Int, val pressLight: Int, val releaseLight: Int) {
    LEFT(KeyEvent.KEYCODE_F7, 106, 107), RIGHT(KeyEvent.KEYCODE_F8, 108, 109);

    companion object {
        private const val DEVICE_PREFIX = "nubia_tgk"

        fun isTriggerDevice(device: InputDevice?): Boolean {
            if (device == null) return false
            if (device.name.startsWith(DEVICE_PREFIX)) return true
            return Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q &&
                device.name.isEmpty() && !device.isVirtual && !device.isExternal &&
                device.supportsSource(InputDevice.SOURCE_KEYBOARD) &&
                device.hasKeys(LEFT.keyCode, RIGHT.keyCode).all { it }
        }

        fun of(event: KeyEvent): AirTrigger? =
            entries.firstOrNull { it.keyCode == event.keyCode }?.takeIf { isTriggerDevice(event.device) }
    }
}

object RedMagicAirTriggers {
    private const val TAG = "AirTriggers"
    private const val AUTHORITY = "cn.nubia.tgk.data.TgkDataProvider"
    private val URI = Uri.parse("content://$AUTHORITY")
    private const val OPEN = "openTouchGameKeyDistribute"
    private const val CLOSE = "closeTouchGameKeyDistribute"
    private const val PREFS = "redmagic-air-triggers"
    private const val OWNED = "distribute-owned"
    private const val SHOULDER_LIGHT_ON = 110
    private const val SHOULDER_LIGHT_OFF = 111
    private const val SHOULDER_SETTINGS = "lighting_shoulder_config_json"
    private val REAPPLY_MS = longArrayOf(1_000, 5_000)
    private val worker: Executor = ThreadPoolExecutor(0, 1, 10, TimeUnit.SECONDS, LinkedBlockingQueue()) { Thread(it, "air-triggers") }
    private val main = Handler(Looper.getMainLooper())
    private var reapply: Runnable? = null

    @Suppress("DEPRECATION")
    fun supported(context: Context) = context.packageManager.resolveContentProvider(AUTHORITY, 0) != null &&
        InputDevice.getDeviceIds().any { AirTrigger.isTriggerDevice(InputDevice.getDevice(it)) }

    fun open(context: Context, led: AirLed) {
        val app = context.applicationContext
        cancelReapply()
        worker.execute { apply(app, led) }
        val again = Runnable { worker.execute { apply(app, led) } }
        reapply = again
        REAPPLY_MS.forEach { main.postDelayed(again, it) }
    }

    fun restore(context: Context) {
        val app = context.applicationContext
        cancelReapply()
        worker.execute {
            val prefs = app.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            if (!prefs.getBoolean(OWNED, false)) return@execute
            ColorfulLights.request(SHOULDER_LIGHT_OFF)
            if (call(app, CLOSE)) prefs.edit().remove(OWNED).commit()
        }
    }

    private fun apply(app: Context, led: AirLed) {
        val prefs = app.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        if (!prefs.getBoolean(OWNED, false) && Settings.Global.getInt(app.contentResolver, OPEN, 0) != 1)
            prefs.edit().putBoolean(OWNED, true).commit()
        call(app, OPEN)
        if (!prefs.getBoolean(OWNED, false)) return
        ColorfulLights.request(SHOULDER_LIGHT_ON)
        ColorfulLights.setEffect(shoulderEffect(Settings.Global.getString(app.contentResolver, SHOULDER_SETTINGS), led))
        AirTrigger.entries.forEach { ColorfulLights.request(it.releaseLight) }
    }

    fun shoulderEffect(settings: String?, led: AirLed): String = settings
        ?.let { runCatching { JSONObject(it).optJSONObject("shoulder_effects")?.optString(led.effect) }.getOrNull() }
        ?.takeIf { it.length == 8 } ?: led.fallback

    fun touched(context: Context, trigger: AirTrigger, down: Boolean, vibrate: Boolean) {
        worker.execute { ColorfulLights.request(if (down) trigger.pressLight else trigger.releaseLight) }
        if (down && vibrate) click(context)
    }

    private fun click(context: Context) {
        val vibrator = if (Build.VERSION.SDK_INT >= 31) context.getSystemService(VibratorManager::class.java)?.defaultVibrator
        else @Suppress("DEPRECATION") (context.getSystemService(Context.VIBRATOR_SERVICE) as? Vibrator)
        if (vibrator?.hasVibrator() != true) return
        if (Build.VERSION.SDK_INT >= 29) vibrator.vibrate(VibrationEffect.createPredefined(VibrationEffect.EFFECT_CLICK))
        else vibrator.vibrate(VibrationEffect.createOneShot(20, VibrationEffect.DEFAULT_AMPLITUDE))
    }

    private fun cancelReapply() {
        reapply?.let(main::removeCallbacks)
        reapply = null
    }

    private fun call(context: Context, method: String) = runCatching { context.contentResolver.call(URI, method, null, null) != null }
        .onFailure { Log.w(TAG, "$method failed", it) }.getOrDefault(false)
}

private object ColorfulLights {
    private const val TAG = "AirTriggers"
    private const val SERVICE = "ColorfulLightService"
    private const val INTERFACE = "com.zte.hardware.IColorfulLightManager"
    private const val REQUEST_LIGHT = IBinder.FIRST_CALL_TRANSACTION
    private const val SET_SHOULDER_EFFECT = IBinder.FIRST_CALL_TRANSACTION + 2
    private val binder: IBinder? by lazy {
        runCatching { Class.forName("android.os.ServiceManager").getMethod("getService", String::class.java).invoke(null, SERVICE) as IBinder? }
            .getOrNull()?.takeIf { runCatching { it.interfaceDescriptor }.getOrNull() == INTERFACE }
    }

    fun request(action: Int) = transact(REQUEST_LIGHT) { writeInt(action) }

    fun setEffect(effect: String) = transact(SET_SHOULDER_EFFECT) { writeString(effect) }

    private fun transact(code: Int, write: Parcel.() -> Unit) {
        val binder = binder ?: return
        val data = Parcel.obtain()
        val reply = Parcel.obtain()
        try {
            data.writeInterfaceToken(INTERFACE)
            data.write()
            binder.transact(code, data, reply, 0)
            reply.readException()
        } catch (e: Exception) {
            Log.w(TAG, "light call $code failed", e)
        } finally {
            data.recycle()
            reply.recycle()
        }
    }
}

class AirTriggerInput(
    private val schedule: (Runnable, Long) -> Unit,
    private val cancel: (Runnable) -> Unit,
    private val send: (Int) -> Unit,
) {
    private val setups = EnumMap<AirTrigger, AirSetup>(AirTrigger::class.java)
    private val held = EnumSet.noneOf(AirTrigger::class.java)
    private val pressed = EnumSet.noneOf(AirTrigger::class.java)
    private val timers = EnumMap<AirTrigger, Runnable>(AirTrigger::class.java)

    fun configure(config: PadConfig) {
        if (!config.airTriggers) {
            release()
            return
        }
        for (trigger in AirTrigger.entries) {
            val setup = config.air(trigger)
            if (setups[trigger] == setup) continue
            stop(trigger)
            held.remove(trigger)
            pressed.remove(trigger)
            setups[trigger] = setup
        }
        emit()
    }

    fun onKey(trigger: AirTrigger, down: Boolean): Boolean {
        val setup = setups[trigger] ?: return false
        if (down) {
            if (!held.add(trigger)) return false
            when {
                setup.action == AirAction.LATCH && trigger in pressed -> pressed.remove(trigger)
                trigger !in pressed -> {
                    pressed.add(trigger)
                    if (setup.action == AirAction.RAPID) rapid(trigger, 500L / setup.rate.clicksPerSecond)
                }
            }
        } else {
            if (!held.remove(trigger)) return false
            if (setup.action != AirAction.LATCH) {
                stop(trigger)
                pressed.remove(trigger)
            }
        }
        emit()
        return true
    }

    fun release() {
        AirTrigger.entries.forEach(::stop)
        held.clear()
        pressed.clear()
        emit()
    }

    fun bits(): Int = pressed.fold(0) { acc, t -> acc or (setups[t]?.button?.bit ?: 0) }

    private fun emit() = send(bits())

    private fun rapid(trigger: AirTrigger, halfPeriod: Long) {
        val tick = object : Runnable {
            override fun run() {
                if (!pressed.remove(trigger)) pressed.add(trigger)
                emit()
                schedule(this, halfPeriod)
            }
        }
        timers[trigger] = tick
        schedule(tick, halfPeriod)
    }

    private fun stop(trigger: AirTrigger) {
        timers.remove(trigger)?.let(cancel)
    }
}

@Composable
fun AirTriggerGlow(lit: Set<AirTrigger>, modifier: Modifier = Modifier) {
    Canvas(modifier.fillMaxSize()) {
        val width = 78.dp.toPx()
        val height = 33.dp.toPx()
        val side = 37.dp.toPx()
        val top = 2.dp.toPx()
        for (trigger in lit) {
            val (color, fade) = if (trigger == AirTrigger.LEFT) GLOW_LEFT else GLOW_RIGHT
            val left = if (trigger == AirTrigger.LEFT) side else size.width - side - width
            val stops = GLOW_STOPS.zip(fade) { at, a -> at to color.copy(alpha = a / 255f) }.toTypedArray()
            drawRect(Brush.verticalGradient(*stops, startY = top, endY = top + height), Offset(left, top), Size(width, height))
        }
    }
}

private val GLOW_STOPS = listOf(0f, 0.04f, 0.05f, 0.2f, 0.4f, 0.6f, 0.8f, 1f)
private val GLOW_LEFT = Color(230, 23, 57) to listOf(255, 255, 150, 102, 55, 36, 18, 0)
private val GLOW_RIGHT = Color(23, 91, 230) to listOf(255, 255, 151, 94, 41, 27, 14, 0)
