package dev.ps5tools.remote.play

import android.graphics.Canvas
import android.graphics.Color
import android.graphics.DashPathEffect
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RadialGradient
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.Typeface
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.min
import kotlin.math.sin

internal class PadArt(private val density: Float) {
    private val body = Paint(Paint.ANTI_ALIAS_FLAG)
    private val shine = Paint(Paint.ANTI_ALIAS_FLAG)
    private val edge = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val ink = Paint(Paint.ANTI_ALIAS_FLAG).apply { textAlign = Paint.Align.CENTER; typeface = Typeface.create("sans-serif-medium", Typeface.BOLD) }
    private val line = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeCap = Paint.Cap.ROUND; strokeJoin = Paint.Join.ROUND }
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG)
    private val path = Path()
    private val arm = Path()
    private val rect = RectF()

    private fun dp(value: Float) = value * density

    fun glass(canvas: Canvas, shape: Path, pressed: Boolean) {
        shape.computeBounds(rect, false)
        body.color = if (pressed) PRESSED else BODY
        body.setShadowLayer(dp(2.5f), 0f, dp(1.5f), SHADOW)
        canvas.drawPath(shape, body)
        body.clearShadowLayer()
        if (!pressed) {
            shine.shader = LinearGradient(0f, rect.top, 0f, rect.top + rect.height() * .55f, SHINE, Color.TRANSPARENT, Shader.TileMode.CLAMP)
            canvas.drawPath(shape, shine)
        }
        edge.color = if (pressed) EDGE_PRESSED else EDGE
        edge.strokeWidth = dp(1.25f)
        canvas.drawPath(shape, edge)
    }

    private fun circle(cx: Float, cy: Float, r: Float): Path = path.apply { reset(); addCircle(cx, cy, r, Path.Direction.CW) }

    private fun roundRect(l: Float, t: Float, r: Float, b: Float, radius: Float): Path = path.apply {
        reset(); addRoundRect(RectF(l, t, r, b), radius, radius, Path.Direction.CW)
    }

    private fun corners(l: Float, t: Float, r: Float, b: Float, tl: Float, tr: Float, br: Float, bl: Float): Path = path.apply {
        reset(); addRoundRect(RectF(l, t, r, b), floatArrayOf(tl, tl, tr, tr, br, br, bl, bl), Path.Direction.CW)
    }

    private fun text(canvas: Canvas, value: String, cx: Float, cy: Float, size: Float, color: Int, maxWidth: Float = Float.MAX_VALUE) {
        ink.textSize = size
        val measured = ink.measureText(value)
        if (measured > maxWidth) ink.textSize = size * maxWidth / measured
        ink.color = color
        canvas.drawText(value, cx, cy - (ink.ascent() + ink.descent()) / 2f, ink)
    }

    fun face(canvas: Canvas, cx: Float, cy: Float, r: Float, button: PadButton, pressed: Boolean) {
        glass(canvas, circle(cx, cy, r), pressed)
        val s = r * .4f
        line.color = if (pressed) ON_ACCENT else INK_SOFT
        line.strokeWidth = r * .12f
        when (button) {
            PadButton.CROSS -> { canvas.drawLine(cx - s, cy - s, cx + s, cy + s, line); canvas.drawLine(cx + s, cy - s, cx - s, cy + s, line) }
            PadButton.CIRCLE -> canvas.drawCircle(cx, cy, s * 1.05f, line)
            PadButton.SQUARE -> canvas.drawRoundRect(RectF(cx - s * .95f, cy - s * .95f, cx + s * .95f, cy + s * .95f), s * .18f, s * .18f, line)
            else -> canvas.drawPath(path.apply { reset(); moveTo(cx, cy - s * 1.1f); lineTo(cx + s * 1.1f, cy + s * .85f); lineTo(cx - s * 1.1f, cy + s * .85f); close() }, line)
        }
    }

    fun shoulder(canvas: Canvas, l: Float, t: Float, r: Float, b: Float, button: PadButton, left: Boolean, pressed: Boolean) {
        val trigger = button == PadButton.L2 || button == PadButton.R2
        val big = (b - t) * if (trigger) .9f else .62f
        val small = dp(5f)
        glass(canvas, if (left) corners(l, t, r, b, big, small, small, small) else corners(l, t, r, b, small, big, small, small), pressed)
        text(canvas, button.name, (l + r) / 2f, (t + b) / 2f, (b - t) * .46f, if (pressed) ON_ACCENT else INK, (r - l) * .8f)
    }

    enum class Icon { CREATE, MENU, HOME, GEAR }

    fun pill(canvas: Canvas, cx: Float, cy: Float, w: Float, h: Float, icon: Icon, pressed: Boolean) {
        val vh = min(h * VISUAL, w * VISUAL / 2.3f)
        val vw = vh * 2.3f
        glass(canvas, roundRect(cx - vw / 2, cy - vh / 2, cx + vw / 2, cy + vh / 2, vh / 2), pressed)
        icon(canvas, cx, cy, vh * 1.1f, icon, if (pressed) ON_ACCENT else INK)
    }

    fun small(canvas: Canvas, cx: Float, cy: Float, r: Float, label: String, pressed: Boolean) {
        val v = r * VISUAL
        glass(canvas, circle(cx, cy, v), pressed)
        text(canvas, label, cx, cy, v * .62f, if (pressed) ON_ACCENT else INK)
    }

    fun round(canvas: Canvas, cx: Float, cy: Float, r: Float, icon: Icon, pressed: Boolean) {
        val v = r * VISUAL
        glass(canvas, circle(cx, cy, v), pressed)
        icon(canvas, cx, cy, v * 1.2f, icon, if (pressed) ON_ACCENT else INK)
    }

    private fun icon(canvas: Canvas, cx: Float, cy: Float, size: Float, icon: Icon, color: Int) {
        val u = size / 28f
        line.color = color
        line.strokeWidth = 3.2f * u
        when (icon) {
            Icon.MENU -> for (dy in intArrayOf(-7, 0, 7)) canvas.drawLine(cx - 11 * u, cy + dy * u, cx + 11 * u, cy + dy * u, line)
            Icon.CREATE -> {
                line.strokeWidth = 2.8f * u
                canvas.drawLine(cx - 8 * u, cy + 8 * u, cx - 2 * u, cy - 8 * u, line)
                canvas.drawLine(cx + u, cy + 8 * u, cx + 4 * u, cy - 2 * u, line)
                canvas.drawLine(cx + 8 * u, cy + 8 * u, cx + 9 * u, cy + 3 * u, line)
            }
            Icon.GEAR -> {
                line.strokeWidth = 2.6f * u
                canvas.drawCircle(cx, cy, 5f * u, line)
                canvas.drawCircle(cx, cy, 10f * u, line)
                line.strokeWidth = 4.2f * u
                for (i in 0 until 8) {
                    val a = i * Math.PI / 4
                    val c = cos(a).toFloat()
                    val n = sin(a).toFloat()
                    canvas.drawLine(cx + c * 11.5f * u, cy + n * 11.5f * u, cx + c * 14f * u, cy + n * 14f * u, line)
                }
            }
            Icon.HOME -> canvas.drawPath(path.apply {
                reset(); moveTo(cx - 13 * u, cy - u); lineTo(cx, cy - 13 * u); lineTo(cx + 13 * u, cy - u)
                moveTo(cx - 9 * u, cy - 4 * u); lineTo(cx - 9 * u, cy + 11 * u); lineTo(cx + 9 * u, cy + 11 * u); lineTo(cx + 9 * u, cy - 4 * u)
            }, line)
        }
    }

    fun dpad(canvas: Canvas, cx: Float, cy: Float, s: Float, held: Int) {
        if (s <= 0f) return
        fill.shader = null
        fill.color = Color.argb(56, 0, 0, 0)
        canvas.drawCircle(cx, cy, s, fill)
        edge.color = Color.argb(36, 255, 255, 255)
        edge.strokeWidth = dp(1f)
        canvas.drawCircle(cx, cy, s, edge)
        val bw = s * .5f
        val tip = s * .14f
        val base = s * .38f
        val top = s * .9f
        val rc = s * .11f
        for (i in 0..3) {
            canvas.save()
            canvas.rotate(i * 90f, cx, cy)
            arm.reset()
            arm.moveTo(cx, cy - tip); arm.lineTo(cx - bw / 2, cy - base); arm.lineTo(cx - bw / 2, cy - top + rc)
            arm.quadTo(cx - bw / 2, cy - top, cx - bw / 2 + rc, cy - top); arm.lineTo(cx + bw / 2 - rc, cy - top)
            arm.quadTo(cx + bw / 2, cy - top, cx + bw / 2, cy - top + rc); arm.lineTo(cx + bw / 2, cy - base); arm.close()
            val on = held and (1 shl i) != 0
            glass(canvas, arm, on)
            val ty = cy - (base + top) / 2f
            val ts = s * .07f
            fill.shader = null
            fill.color = if (on) ON_ACCENT else INK_SOFT
            canvas.drawPath(path.apply { reset(); moveTo(cx, ty - ts); lineTo(cx + ts, ty + ts * .7f); lineTo(cx - ts, ty + ts * .7f); close() }, fill)
            canvas.restore()
        }
    }

    fun stick(canvas: Canvas, cx: Float, cy: Float, radius: Float, kx: Float, ky: Float, active: Boolean) {
        fill.shader = RadialGradient(cx, cy, radius, WELL_IN, WELL_OUT, Shader.TileMode.CLAMP)
        fill.setShadowLayer(dp(2.5f), 0f, dp(1.5f), SHADOW)
        canvas.drawCircle(cx, cy, radius, fill)
        fill.clearShadowLayer()
        fill.shader = null
        edge.color = Color.argb(61, 255, 255, 255)
        edge.strokeWidth = dp(1.25f)
        canvas.drawCircle(cx, cy, radius, edge)
        line.color = Color.argb(71, 255, 255, 255)
        line.strokeWidth = dp(1.4f)
        for (i in 0 until 8) {
            val a = i * Math.PI / 4
            val c = cos(a).toFloat()
            val n = sin(a).toFloat()
            canvas.drawLine(cx + c * (radius - dp(7f)), cy + n * (radius - dp(7f)), cx + c * (radius - dp(3.5f)), cy + n * (radius - dp(3.5f)), line)
        }
        if (active && (kx != 0f || ky != 0f)) {
            val angle = Math.toDegrees(atan2(ky, kx).toDouble()).toFloat()
            line.color = ACCENT
            line.strokeWidth = dp(3f)
            val r = radius - dp(2f)
            canvas.drawArc(RectF(cx - r, cy - r, cx + r, cy + r), angle - 35f, 70f, false, line)
        }
        val k = radius * .46f
        val x = cx + kx
        val y = cy + ky
        glass(canvas, circle(x, y, k), false)
        line.color = if (active) ACCENT else Color.argb(66, 255, 255, 255)
        line.strokeWidth = dp(2.3f)
        line.pathEffect = DashPathEffect(floatArrayOf(dp(1.2f), dp(1.9f)), 0f)
        canvas.drawCircle(x, y, k * .9f, line)
        line.pathEffect = null
        fill.color = Color.argb(56, 0, 0, 0)
        canvas.drawCircle(x, y, k * .6f, fill)
    }

    fun trackpad(canvas: Canvas, l: Float, t: Float, r: Float, b: Float, touching: Boolean) {
        val radius = min(r - l, b - t) * .3f
        fill.shader = null
        fill.color = if (touching) PRESSED else Color.argb(51, 14, 16, 20)
        rect.set(l, t, r, b)
        canvas.drawRoundRect(rect, radius, radius, fill)
        edge.color = if (touching) Color.argb(191, 0x1A, 0x9F, 0xFF) else Color.argb(51, 255, 255, 255)
        edge.strokeWidth = dp(if (touching) 1.5f else 1f)
        canvas.drawRoundRect(rect, radius, radius, edge)
    }

    companion object {
        const val VISUAL = .72f
        val ACCENT = Color.rgb(0x1A, 0x9F, 0xFF)
        val ON_ACCENT = Color.rgb(0x03, 0x11, 0x1F)
        val INK = Color.rgb(0xF4, 0xF7, 0xFB)
        val INK_SOFT = Color.argb(209, 0xF4, 0xF7, 0xFB)
        private val BODY = Color.argb(133, 14, 16, 20)
        private val PRESSED = Color.argb(235, 0x1A, 0x9F, 0xFF)
        private val SHINE = Color.argb(43, 255, 255, 255)
        private val EDGE = Color.argb(77, 255, 255, 255)
        private val EDGE_PRESSED = Color.argb(140, 255, 255, 255)
        private val SHADOW = Color.argb(97, 0, 0, 0)
        private val WELL_IN = Color.argb(140, 5, 7, 10)
        private val WELL_OUT = Color.argb(71, 14, 16, 20)
    }
}
