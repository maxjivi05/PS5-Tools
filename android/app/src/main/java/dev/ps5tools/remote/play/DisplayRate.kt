package dev.ps5tools.remote.play

import android.app.Activity
import android.os.Build
import android.view.Display
import android.view.Surface
import kotlin.math.abs
import kotlin.math.roundToInt

data class ScreenMode(val id: Int, val width: Int, val height: Int, val hz: Float)

object DisplayRate {
    fun targets(modes: List<ScreenMode>, current: ScreenMode): List<Int> {
        val rates = fitting(modes, current).map { it.hz }
        return (USUAL + rates.map { it.roundToInt() }).filter { t -> t >= USUAL.first() && rates.any { even(it, t) } }.distinct().sorted()
    }

    fun pick(modes: List<ScreenMode>, current: ScreenMode, target: Int): ScreenMode? =
        fitting(modes, current).filter { it.hz >= target - 1 }.minWithOrNull(compareBy({ !even(it.hz, target) }, { it.hz }))

    fun targets(activity: Activity): List<Int> = display(activity)?.let { targets(it.supportedModes.map(::mode), mode(it.mode)) }.orEmpty()

    fun request(activity: Activity, surface: Surface?, target: Int) {
        val display = display(activity) ?: return
        val best = pick(display.supportedModes.map(::mode), mode(display.mode), target) ?: return
        prefer(activity, best.id)
        hint(surface, best.hz)
    }

    fun release(activity: Activity, surface: Surface?) {
        prefer(activity, 0)
        hint(surface, 0f)
    }

    private fun fitting(modes: List<ScreenMode>, current: ScreenMode) = modes.filter { it.width == current.width && it.height == current.height }

    private fun even(hz: Float, target: Int): Boolean = (hz / target).let { it > 1 - EVEN_SLACK && abs(it - it.roundToInt()) <= EVEN_SLACK }

    private fun mode(m: Display.Mode) = ScreenMode(m.modeId, m.physicalWidth, m.physicalHeight, m.refreshRate)

    private fun prefer(activity: Activity, modeId: Int) {
        activity.window.attributes = activity.window.attributes.apply { preferredDisplayModeId = modeId }
    }

    private fun hint(surface: Surface?, hz: Float) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R || surface?.isValid != true) return
        try {
            surface.setFrameRate(hz, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT)
        } catch (_: IllegalStateException) {
            return
        }
    }

    @Suppress("DEPRECATION")
    private fun display(activity: Activity) =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) activity.display else activity.windowManager.defaultDisplay

    private val USUAL = listOf(60, 90, 120)
    private const val EVEN_SLACK = 0.02f
}
