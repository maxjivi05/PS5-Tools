package dev.ps5tools.remote.play

import android.graphics.RectF
import kotlinx.serialization.Serializable
import kotlin.math.max
import kotlin.math.min

enum class PadPart(val round: Boolean) {
    DPAD(true), FACE(true), LS(true), RS(true), L3(true), R3(true),
    L1(false), L2(false), R1(false), R2(false), TOUCHPAD(false),
    CREATE(false), PS(true), OPTIONS(false), GEAR(true),
}

@Serializable
enum class StickMode { FIXED, ADAPTIVE, HIDDEN }

@Serializable
enum class AirAction { TAP, LATCH, RAPID }

@Serializable
enum class AirRate(val clicksPerSecond: Int) { LOW(2), NORMAL(5), HIGH(10) }

@Serializable
enum class AirLed(val effect: String, val fallback: String) { OFF("close", "02000000"), STEADY("steady", "02101000"), PULSE("pulse", "02102000") }

@Serializable
data class AirSetup(val button: PadButton, val action: AirAction = AirAction.TAP, val rate: AirRate = AirRate.NORMAL)

@Serializable
data class PadBox(val x: Float, val y: Float, val w: Float, val h: Float)

@Serializable
data class PadConfig(
    val airTriggers: Boolean = false,
    val sticks: StickMode = StickMode.ADAPTIVE,
    val boxes: Map<String, PadBox> = emptyMap(),
    val airVibration: Boolean = true,
    val airScreenLight: Boolean = true,
    val airLed: AirLed = AirLed.STEADY,
    val airLeft: AirSetup = AirSetup(PadButton.L2),
    val airRight: AirSetup = AirSetup(PadButton.R2),
) {
    fun air(trigger: AirTrigger): AirSetup = if (trigger == AirTrigger.LEFT) airLeft else airRight

    fun withAir(trigger: AirTrigger, setup: AirSetup): PadConfig = if (trigger == AirTrigger.LEFT) copy(airLeft = setup) else copy(airRight = setup)

    fun shown(part: PadPart): Boolean = !(airTriggers && (part == PadPart.L2 || part == PadPart.R2))

    fun key(part: PadPart): String = if (airTriggers && (part == PadPart.L1 || part == PadPart.R1)) "air:" + part.name else part.name

    fun with(part: PadPart, box: PadBox?): PadConfig = copy(boxes = if (box == null) boxes - key(part) else boxes + (key(part) to box))

    fun resetLayout(): PadConfig = copy(boxes = emptyMap())
}

data class PadMetrics(val density: Float, val ydpi: Float, val densityDpi: Int)

data class PadInsets(val left: Float = 0f, val top: Float = 0f, val right: Float = 0f, val bottom: Float = 0f)

class PadGeometry(private val w: Float, private val h: Float, metrics: PadMetrics, private val safe: PadInsets = PadInsets()) {
    private val dp = metrics.density
    private val dpi = metrics.ydpi.takeIf { it in metrics.densityDpi * .6f..metrics.densityDpi * 1.6f } ?: metrics.densityDpi.toFloat()
    private val unit = minOf(
        min(w / REF_W, h / REF_H),
        80f / 25.4f * dpi / REF_H,
        if (h / dpi * 25.4f > 110f) h * .55f / 840f else Float.MAX_VALUE,
        (w - safe.left - safe.right).coerceAtLeast(1f) / 1200f,
        (h - safe.top - safe.bottom).coerceAtLeast(1f) / REF_H,
    )

    private fun anchor(value: Float, reference: Float, extent: Float, start: Float, end: Float): Float {
        val low = start + value * unit
        val high = extent - end - (reference - value) * unit
        return when {
            value < reference / 3f -> low
            value > reference * 2f / 3f -> high
            else -> (extent / 2f + (value - reference / 2f) * unit).coerceIn(low, max(low, high))
        }
    }

    private fun x(ref: Float) = anchor(ref, REF_W, w, safe.left, safe.right)

    private fun y(ref: Float) = max(safe.top + ref * unit, h - safe.bottom - (REF_H - ref) * unit)

    private fun box(cx: Float, cy: Float, hw: Float, hh: Float = hw): RectF {
        val bw = hw * 2f * unit
        val bh = hh * 2f * unit
        val l = (cx - bw / 2f).coerceIn(safe.left, max(safe.left, w - safe.right - bw))
        val t = (cy - bh / 2f).coerceIn(safe.top, max(safe.top, h - safe.bottom - bh))
        return RectF(l, t, l + bw, t + bh)
    }

    fun default(part: PadPart, airTriggers: Boolean): RectF {
        val middle = (w + safe.left - safe.right) / 2f
        return when (part) {
            PadPart.DPAD -> box(x(250f), y(395f), CLUSTER)
            PadPart.FACE -> box(x(1350f), y(395f), CLUSTER)
            PadPart.LS -> box(x(STICK_X), y(690f), STICK)
            PadPart.RS -> box(x(REF_W - STICK_X), y(690f), STICK)
            PadPart.L3 -> box(x(STICK_X) + 140f * unit, y(690f) - 105f * unit, 42f)
            PadPart.R3 -> box(x(REF_W - STICK_X) - 140f * unit, y(690f) - 105f * unit, 42f)
            PadPart.L2 -> box(x(120f), y(96f), 80f, 34f)
            PadPart.R2 -> box(x(1480f), y(96f), 80f, 34f)
            PadPart.L1 -> box(x(if (airTriggers) 120f else 310f), y(96f), 80f, 34f)
            PadPart.R1 -> box(x(if (airTriggers) 1480f else 1290f), y(96f), 80f, 34f)
            PadPart.TOUCHPAD -> box(middle, y(175f), 150f, 60f)
            PadPart.GEAR -> box(safe.left + (CHROME_MARGIN_DP + CHROME_SIZE_DP + CHROME_GAP_DP) * dp + 34f * unit, h - safe.bottom - (CHROME_MARGIN_DP + CHROME_SIZE_DP / 2f) * dp, 34f)
            PadPart.CREATE -> box(middle - 160f * unit, y(850f), 50f, 30f)
            PadPart.PS -> box(middle, y(850f), 40f)
            PadPart.OPTIONS -> box(middle + 160f * unit, y(850f), 50f, 30f)
        }
    }

    fun resolve(config: PadConfig): Map<PadPart, RectF> = PadPart.entries.filter(config::shown).associateWith { part ->
        config.boxes[config.key(part)]?.let { b -> RectF(b.x * w, b.y * h, (b.x + b.w) * w, (b.y + b.h) * h) } ?: default(part, config.airTriggers)
    }

    fun store(r: RectF): PadBox = PadBox(r.left / w, r.top / h, r.width() / w, r.height() / h)

    companion object {
        const val REF_W = 1600f
        const val REF_H = 900f
        const val CLUSTER = 154f
        const val STICK = 100f
        const val STICK_X = 420f
        const val CHROME_SIZE_DP = 40f
        const val CHROME_MARGIN_DP = 16f
        const val CHROME_GAP_DP = 12f
        const val FACE_OFFSET = 96f / CLUSTER
        const val FACE_RADIUS = 58f / CLUSTER
    }
}
