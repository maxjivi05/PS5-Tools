package dev.ps5tools.remote.play

import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt
import kotlin.math.roundToLong

data class PaceStep(val phase: Float, val atNs: Long, val byNs: Long) {
    val real get() = phase >= 1f
}

data class PacePlan(val show: Boolean, val steps: List<PaceStep> = emptyList(), val overBudget: Boolean = false) {
    val generated get() = steps.count { !it.real }
}

class FrameGenPacer(private val streamNs: Long, private val target: Int) {
    private val source = SourceRate(streamNs)
    private var refreshNs = streamNs
    private var vsyncNs = 0L
    private var firstCostNs = FIRST_COST_NS
    private var nextCostNs = FIRST_COST_NS
    private var shownNs = 0L
    private var idealNs = 0.0
    private var delayNs = 0.0
    private var owedNs = 0.0
    private var slackNs = Double.MAX_VALUE
    private var pairs = 0
    private var divider = 0
    private var even = false
    private var waited = 0

    fun display(refreshNs: Long, vsyncNs: Long) {
        if (refreshNs > 0) this.refreshNs = refreshNs
        this.vsyncNs = vsyncNs
    }

    fun cost(ns: Long, first: Boolean) {
        if (first) firstCostNs = settled(firstCostNs, ns) else nextCostNs = settled(nextCostNs, ns)
    }

    fun reset() {
        source.reset()
        divider = 0
    }

    fun next(frame: SourceFrame, most: Int): PacePlan {
        val beforeNs = source.contentNs
        val kind = source.take(frame)
        if (kind == SourceKind.REPEAT) return PacePlan(show = false)
        val wanted = if (kind == SourceKind.RESTART || frame.waiting >= BEHIND) 0 else dividerFor(most)
        val began = wanted != divider
        divider = wanted
        if (wanted == 0) return plain(frame)
        return pair(frame, beforeNs, began, kind == SourceKind.CUT, most)
    }

    private fun plain(frame: SourceFrame): PacePlan {
        val soonest = slotFrom(frame.nowNs + refreshNs)
        val slot = if (shownNs == 0L) soonest else max(soonest, slotNear(shownNs) + 1)
        waited = if (slot > soonest) waited + 1 else 0
        if (waited > CATCH_UP) {
            waited = 0
            return PacePlan(show = true)
        }
        shownNs = timeOf(slot)
        return PacePlan(show = true, steps = listOf(real(shownNs)))
    }

    private fun pair(frame: SourceFrame, beforeNs: Long, began: Boolean, cut: Boolean, most: Int): PacePlan {
        val period = periodNs()
        val spanNs = (source.contentNs - beforeNs).toDouble()
        val ready = frame.nowNs + refreshNs + firstCostNs
        val ratio = source.spanNs / period
        even = abs(ratio - ratio.roundToInt()) < if (even && !began) EVEN_RATIO * 2 else EVEN_RATIO
        if (began) idealNs = max(shownNs, frame.nowNs).toDouble() else if (locked(period)) idealNs = shownNs.toDouble()
        idealNs += period
        var slotNs = snap(idealNs)
        val behind = ready - slotNs
        if (behind > 0) {
            val held = ceil(behind / period)
            if (!began) delayNs += held * period
            idealNs += held * period
            slotNs = snap(idealNs)
        }
        if (began) {
            delayNs = slotNs - beforeNs - period
            settle()
        } else {
            glide(if (even) (slotNs - ready).toDouble() else beforeNs + delayNs + period * REAL_REACH - ready, period)
        }
        if (even) {
            val ahead = (slotNs - delayNs - source.contentNs) / period
            steer((ahead - ahead.roundToInt()) * period, period)
        }

        val steps = mutableListOf<PaceStep>()
        val reach = period * REAL_REACH
        while (steps.size < MOST_STEPS) {
            val aheadNs = source.contentNs - (slotNs - delayNs)
            if (aheadNs < -reach && steps.isNotEmpty()) break
            val phase = if (aheadNs <= reach) 1f else (1 - aheadNs / spanNs).toFloat()
            shownNs = slotNs
            if (!even && abs(aheadNs) < period * LOCK_REACH) steer(-aheadNs, period)
            if (phase > 0f) steps += PaceStep(phase, aim(slotNs), slotNs - refreshNs / 2)
            idealNs += period
            slotNs = snap(idealNs)
            if (phase >= 1f) break
        }
        idealNs -= period
        val kept = limited(if (cut) steps.filter { it.phase >= CUT_PHASE }.take(1).map { it.copy(phase = 1f) } else steps, most)
        val work = kept.count { !it.real }.let { if (it == 0) 0L else firstCostNs + (it - 1) * nextCostNs }
        val overBudget = work > spanNs * BUDGET
        if (overBudget) cost(0, first = true)
        return PacePlan(show = true, steps = kept, overBudget = overBudget)
    }

    private fun limited(steps: List<PaceStep>, most: Int): List<PaceStep> {
        val extra = steps.count { !it.real } - most
        if (extra <= 0) return steps
        return if (steps.last().real) steps.drop(extra) else steps.drop(extra - 1).let { it.dropLast(1) + it.last().copy(phase = 1f) }
    }

    private fun steer(byNs: Double, period: Double) {
        delayNs += byNs.coerceIn(-period * STEER, period * STEER)
    }

    private fun locked(period: Double) = period % refreshNs == 0.0

    private fun snap(ns: Double) = timeOf(slotNear(ns.roundToLong()))

    private fun settle() {
        slackNs = Double.MAX_VALUE
        pairs = 0
        owedNs = 0.0
    }

    private fun glide(slack: Double, period: Double) {
        slackNs = min(slackNs, slack)
        if (owedNs > 0) {
            val step = min(owedNs, period * GLIDE)
            delayNs -= step
            owedNs -= step
            if (owedNs <= 0) settle()
            return
        }
        if (++pairs < SLACK_PAIRS) return
        val spare = slackNs - refreshNs * SPARE
        settle()
        if (even && spare >= period) owedNs = period else if (!even && spare > period * GLIDE * 2) owedNs = min(spare, period)
    }

    private fun dividerFor(most: Int): Int {
        val fps = source.fps
        if (most == 0 || !source.known) return 0
        if (fps >= target * (if (divider == 0) ENTER else LEAVE)) return 0
        val enough = (most + 1) * fps
        val best = (1..MOST_DIVIDER).firstOrNull { target.toDouble() / it <= enough * if (it == divider) KEEP else FIT } ?: return 0
        return if (target.toDouble() / best < fps * WORTH) 0 else best
    }

    private fun periodNs(): Double {
        val exact = 1e9 / target * divider
        val vsyncs = (exact / refreshNs).roundToInt()
        return if (vsyncs >= 1 && abs(exact / refreshNs - vsyncs) < vsyncs * NEAR_VSYNC) vsyncs.toDouble() * refreshNs else max(exact, refreshNs.toDouble())
    }

    private fun real(slotNs: Long) = PaceStep(1f, aim(slotNs), slotNs)

    private fun settled(now: Long, ns: Long) = if (ns > now) ns else now - (now - ns) / COST_DECAY

    private fun timeOf(slot: Long) = vsyncNs + slot * refreshNs

    private fun aim(slotNs: Long) = slotNs - refreshNs / 2

    private fun slotFrom(ns: Long) = Math.floorDiv(ns - vsyncNs + refreshNs - 1, refreshNs)

    private fun slotNear(ns: Long) = Math.floorDiv(ns - vsyncNs + refreshNs / 2, refreshNs)

    companion object {
        const val FIRST_COST_NS = 4_000_000L
        private const val COST_DECAY = 16
        private const val BEHIND = 2
        private const val MOST_STEPS = 12
        private const val MOST_DIVIDER = 8
        private const val CATCH_UP = 60
        private const val EVEN_RATIO = 0.04
        private const val NEAR_VSYNC = 0.03
        private const val STEER = 0.04
        private const val REAL_REACH = 0.1
        private const val LOCK_REACH = 0.17
        private const val CUT_PHASE = 0.5f
        private const val BUDGET = 0.9
        private const val GLIDE = 0.05
        private const val SPARE = 0.25
        private const val SLACK_PAIRS = 40
        private const val ENTER = 0.93
        private const val LEAVE = 0.97
        private const val FIT = 1.01
        private const val KEEP = 1.05
        private const val WORTH = 1.15
    }
}
