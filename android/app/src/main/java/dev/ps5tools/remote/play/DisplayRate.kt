package dev.ps5tools.remote.play

import android.app.Activity
import android.os.Build
import android.view.Surface
import kotlin.math.abs
import kotlin.math.roundToInt

data class ScreenMode(val id: Int, val width: Int, val height: Int, val hz: Float)

object DisplayRate {
    fun pick(modes: List<ScreenMode>, current: ScreenMode, streamFps: Int): ScreenMode? {
        val doubled = streamFps * 2
        val fitting = modes.filter { it.width == current.width && it.height == current.height && it.hz >= doubled - 1 }
        return fitting.minWithOrNull(compareBy({ abs(it.hz / doubled - (it.hz / doubled).roundToInt()) > EVEN_SLACK }, { it.hz }))
    }

    fun request(activity: Activity, surface: Surface?, streamFps: Int) {
        val display = display(activity) ?: return
        val current = display.mode.let { ScreenMode(it.modeId, it.physicalWidth, it.physicalHeight, it.refreshRate) }
        val best = pick(display.supportedModes.map { ScreenMode(it.modeId, it.physicalWidth, it.physicalHeight, it.refreshRate) }, current, streamFps) ?: return
        prefer(activity, best.id)
        hint(surface, best.hz)
    }

    fun release(activity: Activity, surface: Surface?) {
        prefer(activity, 0)
        hint(surface, 0f)
    }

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

    private const val EVEN_SLACK = 0.02f
}
