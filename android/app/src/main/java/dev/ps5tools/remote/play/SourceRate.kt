package dev.ps5tools.remote.play

import kotlin.math.abs
import kotlin.math.max
import kotlin.math.roundToLong

data class SourceFrame(
    val stampNs: Long,
    val nowNs: Long,
    val waiting: Int = 0,
    val mean: Float = 1f,
    val peak: Float = 1f,
    val histogram: Float = 0f,
)

enum class SourceKind { REPEAT, NEXT, CUT, RESTART }

class SourceRate(private val streamNs: Long) {
    private val gaps = ArrayDeque<Int>()
    private var gridNs = 0L
    private var sinceNew = 0
    private var odd = 0
    private var started = false

    var contentNs = 0L
        private set
    var ticks = 0.0
        private set

    val known get() = gaps.size >= FEWEST
    val spanNs get() = (ticks * streamNs).roundToLong()
    val fps get() = if (known) 1e9 / (ticks * streamNs) else 0.0

    fun reset() {
        gaps.clear()
        started = false
        sinceNew = 0
        odd = 0
        ticks = 0.0
    }

    fun take(frame: SourceFrame): SourceKind {
        val first = !started
        sinceNew += track(frame.stampNs)
        started = true
        if (first) return restart()
        if (repeats(frame)) {
            if (sinceNew < STILL_TICKS) return SourceKind.REPEAT
            return restart()
        }
        val gap = sinceNew
        if (gap > MOST_TICKS) return restart()
        sinceNew = 0
        if (!learn(gap)) return restart()
        val expected = contentNs + spanNs
        val pulled = expected + (gridNs - expected) / CONTENT_PULL
        val reach = (streamNs * CONTENT_REACH).toLong()
        contentNs = max(pulled.coerceIn(gridNs - reach, gridNs + reach), contentNs + streamNs / 4)
        return if (frame.mean > CUT_MEAN && frame.histogram > CUT_HISTOGRAM) SourceKind.CUT else SourceKind.NEXT
    }

    private fun restart(): SourceKind {
        gaps.clear()
        ticks = 0.0
        odd = 0
        sinceNew = 0
        contentNs = gridNs
        return SourceKind.RESTART
    }

    private fun repeats(frame: SourceFrame): Boolean {
        val early = !known || sinceNew < ticks - EXPECT_SLACK
        val late = known && sinceNew > ticks + EXPECT_SLACK
        val scale = if (late) 0.5f else if (known && early) 2f else 1f
        return frame.mean < SAME_MEAN * scale && frame.peak < SAME_PEAK * scale
    }

    private fun learn(gap: Int): Boolean {
        if (known && abs(gap - ticks) >= ODD_TICKS) {
            if (++odd < ODD_LIMIT) return true
            gaps.clear()
        }
        odd = 0
        gaps.addLast(gap)
        if (gaps.size > MOST_GAPS) gaps.removeFirst()
        ticks = gaps.average()
        if (gaps.size > RECENT) {
            val recent = gaps.takeLast(RECENT).average()
            if (abs(recent - ticks) > CHANGED_TICKS) {
                while (gaps.size > RECENT) gaps.removeFirst()
                ticks = recent
            }
        }
        return true
    }

    private fun track(stampNs: Long): Int {
        if (!started) {
            gridNs = stampNs
            return 1
        }
        val steps = max(1L, ((stampNs - gridNs).toDouble() / streamNs).roundToLong())
        val expected = gridNs + steps * streamNs
        val error = stampNs - expected
        gridNs = if (abs(error) > streamNs || steps > STILL_TICKS) stampNs else expected + error / GRID_PULL
        return minOf(steps, STILL_TICKS.toLong()).toInt()
    }

    companion object {
        const val SAME_MEAN = 0.001f
        const val SAME_PEAK = 0.03f
        const val CUT_MEAN = 0.12f
        const val CUT_HISTOGRAM = 0.45f
        const val STILL_TICKS = 8
        const val MOST_TICKS = 5
        const val FEWEST = 3
        private const val MOST_GAPS = 20
        private const val RECENT = 6
        private const val CHANGED_TICKS = 0.3
        private const val ODD_TICKS = 1.5
        private const val ODD_LIMIT = 2
        private const val EXPECT_SLACK = 0.6
        private const val CONTENT_PULL = 10
        private const val CONTENT_REACH = 0.75
        private const val GRID_PULL = 10
    }
}
