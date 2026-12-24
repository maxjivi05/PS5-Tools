package dev.ps5tools.remote.play

import android.graphics.Canvas
import android.graphics.RectF
import android.view.HapticFeedbackConstants
import android.view.ViewConfiguration
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.displayCutout
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.input.pointer.PointerId
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.unit.LayoutDirection
import kotlin.math.abs
import kotlin.math.hypot
import kotlin.math.min

@kotlinx.serialization.Serializable
enum class PadButton(val bit: Int) {
    CROSS(1 shl 0),
    CIRCLE(1 shl 1),
    SQUARE(1 shl 2),
    TRIANGLE(1 shl 3),
    UP(1 shl 4),
    DOWN(1 shl 5),
    LEFT(1 shl 6),
    RIGHT(1 shl 7),
    L1(1 shl 8),
    R1(1 shl 9),
    L2(1 shl 10),
    R2(1 shl 11),
    L3(1 shl 12),
    R3(1 shl 13),
    CREATE(1 shl 14),
    OPTIONS(1 shl 15),
    PS(1 shl 16),
    TOUCHPAD(1 shl 17),
}

data class PadState(
    val buttons: Int = 0,
    val lx: Float = 0f,
    val ly: Float = 0f,
    val rx: Float = 0f,
    val ry: Float = 0f,
    val l2: Float = 0f,
    val r2: Float = 0f,
) {
    fun pressed(b: PadButton) = buttons and b.bit != 0
}

private val DPAD = listOf(PadButton.UP, PadButton.RIGHT, PadButton.DOWN, PadButton.LEFT)
private val FACE = listOf(PadButton.TRIANGLE, PadButton.CIRCLE, PadButton.CROSS, PadButton.SQUARE)
private val FACE_DIRS = listOf(0f to -1f, 1f to 0f, 0f to 1f, -1f to 0f)
private val SINGLE = mapOf(
    PadPart.L1 to PadButton.L1, PadPart.L2 to PadButton.L2, PadPart.R1 to PadButton.R1, PadPart.R2 to PadButton.R2,
    PadPart.L3 to PadButton.L3, PadPart.R3 to PadButton.R3, PadPart.TOUCHPAD to PadButton.TOUCHPAD,
    PadPart.CREATE to PadButton.CREATE, PadPart.OPTIONS to PadButton.OPTIONS, PadPart.PS to PadButton.PS,
)

internal class StickLive {
    var owner: PointerId? = null
    var ox = 0f
    var oy = 0f
    var kx = 0f
    var ky = 0f
    var radius = 1f
    var click = false
    var lastUp = 0L
    var downAt = 0L
    var downX = 0f
    var downY = 0f
    var travel = 0f
    val touching get() = owner != null

    fun rest() {
        owner = null
        click = false
        kx = 0f
        ky = 0f
    }
}

internal class PadLive {
    val held = mutableSetOf<PadButton>()
    val owners = mutableMapOf<PointerId, PadPart>()
    val sticks = mapOf(PadPart.LS to StickLive(), PadPart.RS to StickLive())
    var gear = false

    fun clear() {
        held.clear()
        owners.clear()
        sticks.values.forEach { it.rest() }
        gear = false
    }

    fun dpadBits(): Int = DPAD.foldIndexed(0) { i, acc, b -> if (b in held) acc or (1 shl i) else acc }
}

internal fun RectF.radius() = min(width(), height()) / 2f

internal fun facePoint(r: RectF, i: Int): Pair<Float, Float> {
    val off = r.radius() * PadGeometry.FACE_OFFSET
    return r.centerX() + FACE_DIRS[i].first * off to r.centerY() + FACE_DIRS[i].second * off
}

internal fun drawPad(canvas: Canvas, art: PadArt, rects: Map<PadPart, RectF>, mode: StickMode, live: PadLive, density: Float, editing: Boolean = false) {
    rects.forEach { (part, r) ->
        when (part) {
            PadPart.DPAD -> art.dpad(canvas, r.centerX(), r.centerY(), r.radius(), live.dpadBits())
            PadPart.FACE -> FACE.forEachIndexed { i, b ->
                val (x, y) = facePoint(r, i)
                art.face(canvas, x, y, r.radius() * PadGeometry.FACE_RADIUS, b, b in live.held)
            }
            PadPart.LS, PadPart.RS -> {
                val s = live.sticks.getValue(part)
                if (mode == StickMode.HIDDEN && !s.touching && !editing) return@forEach
                val floating = mode != StickMode.FIXED && s.touching
                art.stick(canvas, if (floating) s.ox else r.centerX(), if (floating) s.oy else r.centerY(), r.radius() - 2f * density,
                    s.kx, s.ky, s.touching || s.click)
            }
            PadPart.L3, PadPart.R3 -> art.small(canvas, r.centerX(), r.centerY(), r.radius(), part.name, SINGLE.getValue(part) in live.held)
            PadPart.L1, PadPart.L2, PadPart.R1, PadPart.R2 -> {
                val b = SINGLE.getValue(part)
                art.shoulder(canvas, r.left, r.top, r.right, r.bottom, b, part == PadPart.L1 || part == PadPart.L2, b in live.held)
            }
            PadPart.TOUCHPAD -> art.trackpad(canvas, r.left, r.top, r.right, r.bottom, PadButton.TOUCHPAD in live.held)
            PadPart.CREATE -> art.pill(canvas, r.centerX(), r.centerY(), r.width(), r.height(), PadArt.Icon.CREATE, PadButton.CREATE in live.held)
            PadPart.OPTIONS -> art.pill(canvas, r.centerX(), r.centerY(), r.width(), r.height(), PadArt.Icon.MENU, PadButton.OPTIONS in live.held)
            PadPart.PS -> art.round(canvas, r.centerX(), r.centerY(), r.radius(), PadArt.Icon.HOME, PadButton.PS in live.held)
            PadPart.GEAR -> art.round(canvas, r.centerX(), r.centerY(), r.radius(), PadArt.Icon.GEAR, live.gear)
        }
    }
}

@Composable
internal fun rememberPadGeometry(w: Float, h: Float): PadGeometry {
    val metrics = LocalContext.current.resources.displayMetrics
    val density = LocalDensity.current
    val cutout = WindowInsets.displayCutout
    val left = cutout.getLeft(density, LayoutDirection.Ltr).toFloat()
    val right = cutout.getRight(density, LayoutDirection.Ltr).toFloat()
    val top = cutout.getTop(density).toFloat()
    val bottom = cutout.getBottom(density).toFloat()
    return remember(w, h, left, right, top, bottom) {
        PadGeometry(w, h, PadMetrics(metrics.density, metrics.ydpi, metrics.densityDpi), PadInsets(left, top, right, bottom))
    }
}

@Composable
fun PadOverlay(
    config: PadConfig,
    onChange: (PadState) -> Unit,
    onSettings: () -> Unit,
    modifier: Modifier = Modifier,
    opacity: Float = 0.85f,
) {
    val density = LocalDensity.current.density
    val view = LocalView.current
    val emit by rememberUpdatedState(onChange)
    val settings by rememberUpdatedState(onSettings)
    val art = remember(density) { PadArt(density) }
    val live = remember { PadLive() }
    val slop = remember(view) { ViewConfiguration.get(view.context).scaledTouchSlop.toFloat() }
    var frame by remember { mutableIntStateOf(0) }
    DisposableEffect(live) {
        onDispose {
            live.clear()
            emit(state(live))
        }
    }
    BoxWithConstraints(modifier.fillMaxSize()) {
        val geometry = rememberPadGeometry(constraints.maxWidth.toFloat(), constraints.maxHeight.toFloat())
        val rects = remember(geometry, config) { geometry.resolve(config) }
        val current by rememberUpdatedState(rects)
        val mode by rememberUpdatedState(config.sticks)
        androidx.compose.foundation.Canvas(
            Modifier.fillMaxSize().graphicsLayer { alpha = opacity }.pointerInput(live) {
                awaitPointerEventScope {
                    while (true) {
                        val event = awaitPointerEvent()
                        var changed = false
                        val r = current
                        for (change in event.changes) {
                            val id = change.id
                            val p = change.position
                            val now = change.uptimeMillis
                            when {
                                change.pressed && !change.previousPressed -> {
                                    val part = pick(r, live, mode, p, density)
                                    if (part != null) {
                                        live.owners[id] = part
                                        press(part, id, r.getValue(part), live, p, now, mode)
                                        view.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY)
                                        changed = true
                                    }
                                }
                                change.pressed -> {
                                    val part = live.owners[id]
                                    val rect = part?.let { r[it] }
                                    if (part != null && rect != null && slide(part, rect, live, p)) {
                                        if (part == PadPart.FACE || part == PadPart.DPAD) view.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY)
                                        changed = true
                                    }
                                }
                                else -> live.owners.remove(id)?.let { part ->
                                    if (release(part, live, now, p, slop)) {
                                        live.clear()
                                        settings()
                                    }
                                    changed = true
                                }
                            }
                            change.consume()
                        }
                        if (changed) {
                            frame++
                            emit(state(live))
                        }
                    }
                }
            },
        ) {
            frame.let { }
            drawPad(drawContext.canvas.nativeCanvas, art, rects, config.sticks, live, density)
        }
    }
}

private fun hit(part: PadPart, rect: RectF, p: Offset, slack: Float): Boolean = if (part.round)
    hypot(p.x - rect.centerX(), p.y - rect.centerY()) <= rect.radius() + slack
else p.x in rect.left - slack..rect.right + slack && p.y in rect.top - slack..rect.bottom + slack

private fun pick(r: Map<PadPart, RectF>, live: PadLive, mode: StickMode, p: Offset, density: Float): PadPart? {
    val taken = live.owners.values.toSet()
    val buttons = r.filterKeys { it != PadPart.LS && it != PadPart.RS && (it !in taken || it == PadPart.DPAD || it == PadPart.FACE) }
    buttons.entries.lastOrNull { (part, rect) -> hit(part, rect, p, 0f) }?.let { return it.key }
    buttons.entries.filter { (part, rect) -> hit(part, rect, p, rect.radius() * .25f) }
        .minByOrNull { (_, rect) -> hypot(p.x - rect.centerX(), p.y - rect.centerY()) }?.let { return it.key }
    val sticks = r.filterKeys { (it == PadPart.LS || it == PadPart.RS) && it !in taken }
    if (mode == StickMode.FIXED) return sticks.entries.firstOrNull { (part, rect) -> hit(part, rect, p, rect.radius() * .25f) }?.key
    if (buttons.any { (part, rect) -> hit(part, rect, p, rect.radius() * .25f + ADAPTIVE_CLEARANCE_DP * density) }) return null
    return sticks.entries.filter { (part, rect) -> hit(part, rect, p, 0f) || captures(part, rect, p) }
        .minByOrNull { (_, rect) -> hypot(p.x - rect.centerX(), p.y - rect.centerY()) }?.key
}

private fun captures(part: PadPart, rect: RectF, p: Offset): Boolean {
    val dx = if (part == PadPart.LS) maxOf(0f, p.x - rect.centerX()) else p.x - rect.centerX()
    val dy = p.y - rect.centerY()
    val limit = rect.radius() * ADAPTIVE_REACH
    return dx * dx + dy * dy <= limit * limit
}

private fun press(part: PadPart, id: PointerId, rect: RectF, live: PadLive, p: Offset, now: Long, mode: StickMode) {
    when (part) {
        PadPart.LS, PadPart.RS -> {
            val s = live.sticks.getValue(part)
            s.owner = id
            s.radius = rect.radius()
            s.downAt = now
            s.downX = p.x
            s.downY = p.y
            s.travel = 0f
            s.ox = if (mode == StickMode.FIXED) rect.centerX() else p.x
            s.oy = if (mode == StickMode.FIXED) rect.centerY() else p.y
            s.click = s.lastUp != 0L && now - s.lastUp < CLICK_MS
            follow(s, p)
        }
        PadPart.GEAR -> live.gear = true
        PadPart.DPAD, PadPart.FACE -> slide(part, rect, live, p)
        else -> live.held += SINGLE.getValue(part)
    }
}

private fun slide(part: PadPart, rect: RectF, live: PadLive, p: Offset): Boolean = when (part) {
    PadPart.LS, PadPart.RS -> {
        follow(live.sticks.getValue(part), p)
        true
    }
    PadPart.DPAD -> {
        val dx = p.x - rect.centerX()
        val dy = p.y - rect.centerY()
        val len = hypot(dx, dy)
        val next = mutableSetOf<PadButton>()
        if (len > rect.radius() * DPAD_DEAD) {
            if (abs(dx) > len * DIAGONAL) next += if (dx > 0) PadButton.RIGHT else PadButton.LEFT
            if (abs(dy) > len * DIAGONAL) next += if (dy > 0) PadButton.DOWN else PadButton.UP
        }
        val before = DPAD.filter { it in live.held }.toSet()
        live.held.removeAll(DPAD.toSet())
        live.held += next
        before != next
    }
    PadPart.FACE -> {
        val i = FACE.indices.minBy { val (x, y) = facePoint(rect, it); hypot(p.x - x, p.y - y) }
        val (x, y) = facePoint(rect, i)
        val target = FACE[i]
        if (hypot(p.x - x, p.y - y) <= rect.radius() * PadGeometry.FACE_RADIUS * 1.35f && target !in live.held) {
            if (live.owners.values.count { it == PadPart.FACE } <= 1) live.held.removeAll(FACE.toSet())
            live.held += target
            true
        } else false
    }
    else -> false
}

private fun follow(s: StickLive, p: Offset) {
    s.travel = maxOf(s.travel, hypot(p.x - s.downX, p.y - s.downY))
    var dx = p.x - s.ox
    var dy = p.y - s.oy
    val d = hypot(dx, dy)
    if (d > s.radius) {
        dx = dx / d * s.radius
        dy = dy / d * s.radius
    }
    s.kx = dx
    s.ky = dy
}

private fun release(part: PadPart, live: PadLive, now: Long, p: Offset, slop: Float): Boolean {
    when (part) {
        PadPart.LS, PadPart.RS -> {
            val s = live.sticks.getValue(part)
            s.travel = maxOf(s.travel, hypot(p.x - s.downX, p.y - s.downY))
            s.lastUp = if (!s.click && now - s.downAt <= TAP_MS && s.travel <= slop) now else 0L
            s.rest()
        }
        PadPart.GEAR -> {
            live.gear = false
            return true
        }
        PadPart.DPAD -> live.held.removeAll(DPAD.toSet())
        PadPart.FACE -> if (live.owners.values.none { it == PadPart.FACE }) live.held.removeAll(FACE.toSet())
        else -> live.held -= SINGLE.getValue(part)
    }
    return false
}

internal fun state(live: PadLive): PadState {
    var bits = live.held.fold(0) { acc, b -> acc or b.bit }
    val ls = live.sticks.getValue(PadPart.LS)
    val rs = live.sticks.getValue(PadPart.RS)
    if (ls.click) bits = bits or PadButton.L3.bit
    if (rs.click) bits = bits or PadButton.R3.bit
    return PadState(
        buttons = bits,
        lx = ls.kx / ls.radius,
        ly = ls.ky / ls.radius,
        rx = rs.kx / rs.radius,
        ry = rs.ky / rs.radius,
        l2 = if (PadButton.L2 in live.held) 1f else 0f,
        r2 = if (PadButton.R2 in live.held) 1f else 0f,
    )
}

private const val ADAPTIVE_REACH = 1.7146428f
private const val ADAPTIVE_CLEARANCE_DP = 2f
private const val CLICK_MS = 300L
private const val TAP_MS = 200L
private const val DPAD_DEAD = .22f
private const val DIAGONAL = .38f
