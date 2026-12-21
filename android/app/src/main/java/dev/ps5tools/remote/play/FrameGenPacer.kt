package dev.ps5tools.remote.play

import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToLong

data class SourceFrame(
    val stampNs: Long,
    val nowNs: Long,
    val waiting: Int = 0,
    val mean: Float = 1f,
    val peak: Float = 1f,
    val histogram: Float = 0f,
)

data class PacePlan(
    val show: Boolean,
    val generate: Boolean = false,
    val overBudget: Boolean = false,
    val generatedAt: Long = 0,
    val generatedBy: Long = 0,
    val realAt: Long = 0,
)

class FrameGenPacer(private val streamNs: Long) {
    private var refreshNs = streamNs
    private var vsyncNs = 0L
    private var gridNs = 0L
    private var shownNs = 0L
    private var delayNs = 0L
    private var costNs = FIRST_COST_NS
    private var sinceShown = 0
    private var started = false

    fun display(refreshNs: Long, vsyncNs: Long) {
        if (refreshNs > 0) this.refreshNs = refreshNs
        this.vsyncNs = vsyncNs
    }

    fun cost(ns: Long) {
        costNs = if (ns > costNs) ns else costNs - (costNs - ns) / COST_DECAY
    }

    fun reset() {
        started = false
        sinceShown = 0
        delayNs = 0
    }

    fun next(frame: SourceFrame): PacePlan {
        val steps = track(frame.stampNs)
        val first = !started
        started = true
        sinceShown += steps
        val same = !first && frame.mean < SAME_MEAN && frame.peak < SAME_PEAK
        if (same && sinceShown < STILL_STEPS) return SKIP
        val gap = sinceShown
        sinceShown = 0
        val cut = frame.mean > CUT_MEAN && frame.histogram > CUT_HISTOGRAM
        val lead = refreshNs
        val soonest = slotFrom(frame.nowNs + lead)
        val free = if (shownNs == 0L) Long.MIN_VALUE else slotNear(shownNs) + 1
        val slots = (gap * streamNs + refreshNs * SLOT_SLACK_PERCENT / 100) / refreshNs
        val pair = !first && !same && !cut && gap <= MAX_GAP && frame.waiting == 0 && slots >= 2
        if (!pair) return real(max(soonest, free))

        val half = slots / 2
        val latest = frame.nowNs + lead + slots * refreshNs
        val need = frame.nowNs + lead + costNs + half * refreshNs - gridNs
        delayNs = if (need > delayNs) need else delayNs - (delayNs - need) / DELAY_DECAY
        delayNs = min(delayNs, latest - gridNs)
        val ready = frame.nowNs + lead + costNs - refreshNs / 2
        val steady = free - 1 + slots
        val ideal = gridNs + delayNs
        val keeps = abs(ideal - timeOf(steady)) < refreshNs * HOLD_PERCENT / 100 && timeOf(steady - half) >= ready
        var slot = if (keeps) steady else slotNear(ideal)
        slot = max(min(slot, soonest + slots), free)
        val between = slot - half
        val overBudget = costNs > half * refreshNs
        if (overBudget) costNs -= costNs / COST_DECAY
        if (overBudget || between < free || timeOf(between) < ready) return real(max(min(slot, soonest + half), free)).copy(overBudget = overBudget)
        return real(slot).copy(generate = true, generatedAt = aim(between), generatedBy = timeOf(between) - lead + refreshNs / 2)
    }

    private fun real(slot: Long): PacePlan {
        shownNs = timeOf(slot)
        return PacePlan(show = true, realAt = aim(slot))
    }

    private fun track(stampNs: Long): Int {
        if (!started) {
            gridNs = stampNs
            return 1
        }
        val steps = max(1L, ((stampNs - gridNs).toDouble() / streamNs).roundToLong())
        val expected = gridNs + steps * streamNs
        val error = stampNs - expected
        gridNs = if (abs(error) > streamNs * LOST_STEPS || steps > LOST_STEPS) stampNs else expected + error / GRID_PULL
        return min(steps, STILL_STEPS.toLong()).toInt()
    }

    private fun timeOf(slot: Long) = vsyncNs + slot * refreshNs

    private fun aim(slot: Long) = timeOf(slot) - refreshNs / 2

    private fun slotFrom(ns: Long) = Math.floorDiv(ns - vsyncNs + refreshNs - 1, refreshNs)

    private fun slotNear(ns: Long) = Math.floorDiv(ns - vsyncNs + refreshNs / 2, refreshNs)

    companion object {
        const val SAME_MEAN = 0.001f
        const val SAME_PEAK = 0.03f
        const val CUT_MEAN = 0.12f
        const val CUT_HISTOGRAM = 0.45f
        const val MAX_GAP = 3
        const val STILL_STEPS = 4
        const val FIRST_COST_NS = 4_000_000L
        private const val COST_DECAY = 16
        private const val DELAY_DECAY = 64
        private const val GRID_PULL = 10
        private const val LOST_STEPS = 6L
        private const val SLOT_SLACK_PERCENT = 15
        private const val HOLD_PERCENT = 75
        private val SKIP = PacePlan(show = false)
    }
}
