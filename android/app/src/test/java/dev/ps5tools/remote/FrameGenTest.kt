package dev.ps5tools.remote

import dev.ps5tools.remote.play.DisplayRate
import dev.ps5tools.remote.play.FrameGenClock
import dev.ps5tools.remote.play.FrameGenEngine
import dev.ps5tools.remote.play.FrameGenGuard
import dev.ps5tools.remote.play.FrameGenLoop
import dev.ps5tools.remote.play.FrameGenPacer
import dev.ps5tools.remote.play.FrameGenStop
import dev.ps5tools.remote.play.ScreenMode
import kotlin.math.abs
import kotlin.math.roundToInt
import kotlin.random.Random
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class FrameGenTest {
    private class Shown(val generated: Boolean, val at: Long, val content: Double, val source: Int, val arrived: Long, val phase: Float)

    private class Arrival(val index: Int, val at: Long, val content: Double, val same: Boolean, val cut: Boolean = false)

    private class Bench(
        private val arrivals: List<Arrival>,
        hz: Double,
        target: Int,
        private val costNs: (Long) -> Long = { 2_000_000L },
        override val timed: Boolean = true,
    ) : FrameGenEngine, FrameGenClock {
        val refreshNs = (1e9 / hz).toLong()
        val shown = mutableListOf<Shown>()
        val guard = FrameGenGuard()
        val pacer = FrameGenPacer(STREAM_NS, target).also { it.display(refreshNs, PHASE_NS) }
        val began = arrivals.first().at
        val budgets = mutableListOf<Int>()
        val early = mutableListOf<Int>()
        var failNext = false
        var silent = false
        var attempts = 0
        private var time = began
        private var at = 0
        private var previous: Arrival? = null
        private var current: Arrival? = null
        private var incoming: Arrival? = null
        private var made = 0f

        override fun now() = time

        override fun sleep(ns: Long) {
            if (ns > 0) time += ns
        }

        override fun next(timeoutMs: Int, timing: LongArray, change: FloatArray): Int {
            budgets += guard.most
            if (failNext) return 3
            val arrival = arrivals.getOrNull(at)
            val limit = time + timeoutMs * 1_000_000L
            if (silent || arrival == null || arrival.at > limit) {
                time = limit
                return FrameGenEngine.NONE
            }
            time = maxOf(time, arrival.at) + CONVERT_NS
            at++
            incoming = arrival
            timing[0] = arrival.at
            timing[1] = arrivals.drop(at).takeWhile { it.at <= time }.size.toLong()
            change[0] = if (arrival.same) 0.0001f else if (arrival.cut) 0.3f else 0.03f
            change[1] = if (arrival.same) 0.01f else 0.5f
            change[2] = if (arrival.cut) 0.8f else 0.02f
            return FrameGenEngine.FRAME
        }

        override fun accept() {
            previous = current
            current = incoming
        }

        override fun generate(phase: Float, timeoutNs: Long): Int {
            attempts++
            made = phase
            val cost = costNs(time - began)
            time += minOf(cost, maxOf(0L, timeoutNs))
            return if (cost > timeoutNs) FrameGenEngine.LATE else FrameGenEngine.OK
        }

        override fun present(generated: Boolean, atNs: Long): Int {
            val now = current!!
            early += if (!timed && time < atNs - refreshNs / 2 - FrameGenLoop.UNTIMED_LEAD_NS) 1 else 0
            val content = if (generated) previous!!.content.let { it + (now.content - it) * made } else now.content
            shown += Shown(generated, atNs + refreshNs / 2, content, now.index, now.at + CONVERT_NS, if (generated) made else 1f)
            return FrameGenEngine.OK
        }

        fun play(): FrameGenStop? {
            val loop = FrameGenLoop(this, pacer, guard, this)
            while (at < arrivals.size || failNext) loop.step()?.let { return it }
            return guard.verdict()
        }

        fun settled(fromNs: Long = 2_000_000_000L, toNs: Long = Long.MAX_VALUE) = shown.filter { it.at - began in fromNs until toNs }

        fun gaps(list: List<Shown> = settled()) = list.zipWithNext { a, b -> b.at - a.at }

        fun rate(list: List<Shown> = settled()) = (list.size - 1) * 1e9 / (list.last().at - list.first().at)

        fun delayMs(list: List<Shown> = settled()) = list.map { (it.at - START_NS - it.content - refreshNs - CONVERT_NS) / 1e6 }

        fun unevenMs(list: List<Shown> = settled()) = list.zipWithNext { a, b -> abs((b.content - a.content) - (b.at - a.at)) / 1e6 }
    }

    private fun game(seconds: Double, jitterNs: Long = 0, streamNs: Long = STREAM_NS, cutAt: Int = -1, fps: (Double) -> Double): List<Arrival> {
        val random = Random(7)
        val out = mutableListOf<Arrival>()
        var next = 0.0
        var shown = -1
        var content = 0.0
        val ticks = (seconds * 1e9 / streamNs).toInt()
        for (tick in 0 until ticks) {
            val now = tick * streamNs / 1e9
            val before = shown
            while (next <= now + 1e-6) {
                shown++
                content = next * 1e9
                next += 1 / fps(next)
            }
            val at = START_NS + tick * streamNs + if (jitterNs > 0) random.nextLong(jitterNs) else 0
            out += Arrival(shown, at, content, same = shown == before, cut = shown == cutAt && shown != before)
        }
        return out
    }

    private fun assertInOrder(bench: Bench) {
        bench.shown.zipWithNext().forEach { (a, b) -> assertTrue("${a.at} then ${b.at}", b.at > a.at) }
    }

    private class Case(val fps: Int, val target: Int, val out: Double, val delayMs: Double)

    @Test
    fun everyRateReachesTheTargetEvenly() {
        val wrong = mutableListOf<String>()
        for (fps in listOf(20, 24, 30, 40, 45, 50, 60)) for (target in listOf(60, 90, 120)) {
            val bench = Bench(game(12.0) { fps.toDouble() }, target.toDouble(), target)
            assertNull(bench.play())
            assertInOrder(bench)
            val k = (1..8).first { target.toDouble() / it <= 4.0 * fps + 0.1 }
            val expected = if (fps >= target) fps.toDouble() else target.toDouble() / k
            val list = bench.settled()
            val period = 1e9 / expected
            val even = bench.gaps(list).count { abs(it - period) < bench.refreshNs * 0.1 } / (list.size - 1.0)
            val steps = bench.unevenMs(list)
            val delay = bench.delayMs(list)
            val line = "$fps->$target out %.1f even %.3f content avg %.2f max %.2f ms delay avg %.1f max %.1f ms gen/real %.2f".format(
                bench.rate(list), even, steps.average(), steps.max(), delay.average(), delay.max(), list.count { it.generated } / list.count { !it.generated }.coerceAtLeast(1).toDouble(),
            )
            if (abs(bench.rate(list) - expected) > expected * 0.01 || even < 0.98) wrong += line
            if (list.groupBy { it.source }.values.any { group -> group.count { it.generated } > 3 }) wrong += "$line too many"
            if (fps >= target && bench.attempts > 0) wrong += "$line generated"
        }
        assertTrue(wrong.joinToString("\n"), wrong.isEmpty())
    }

    private fun bench(arrivals: List<Arrival>, target: Int, hz: Double = target.toDouble(), timed: Boolean = true, costNs: (Long) -> Long = { 2_000_000L }) =
        Bench(arrivals, hz, target, costNs, timed)

    private fun Bench.evenShare(list: List<Shown>, rate: Double) = gaps(list).count { abs(it - 1e9 / rate) < refreshNs * 0.1 } / (list.size - 1.0)

    @Test
    fun suddenDropsAndRecoveriesReturnToTheTarget() {
        val bench = bench(game(24.0) { t -> if (t < 6) 60.0 else if (t < 12) 25.0 else if (t < 18) 45.0 else 60.0 }, 60)
        assertNull(bench.play())
        assertInOrder(bench)
        val second = 1_000_000_000L
        listOf(1L to 6L, 8L to 12L, 14L to 18L, 20L to 24L).forEach { (from, to) ->
            val part = bench.settled(from * second, to * second)
            assertEquals("$from-$to", 60.0, bench.rate(part), 0.7)
            assertTrue("$from-$to ${bench.evenShare(part, 60.0)}", bench.evenShare(part, 60.0) > 0.99)
        }
        assertFalse(bench.settled(1 * second, 6 * second).any { it.generated })
        assertFalse(bench.settled(20 * second, 24 * second).any { it.generated })
        assertTrue(bench.delayMs(bench.settled(22 * second)).max() < 20)
        listOf(6L, 12L, 18L).forEach { change ->
            val around = bench.settled(change * second - second / 2, change * second + second)
            assertTrue("$change ${bench.gaps(around).max() / 1e6}", bench.gaps(around).max() <= 100_000_000L)
        }
    }

    @Test
    fun unevenSourcesStayOnTheTarget() {
        val random = Random(3)
        val bench = bench(game(16.0) { 30.0 + random.nextInt(-4, 5) }, 60)
        assertNull(bench.play())
        assertInOrder(bench)
        assertEquals(60.0, bench.rate(), 1.5)
        assertTrue("${bench.evenShare(bench.settled(), 60.0)}", bench.evenShare(bench.settled(), 60.0) > 0.95)
        assertTrue("${bench.unevenMs().average()}", bench.unevenMs().average() < 4)
    }

    @Test
    fun networkJitterAndClockDriftKeepTheTarget() {
        for ((fps, target) in listOf(60 to 60, 60 to 120, 30 to 60, 45 to 60, 40 to 90)) {
            val bench = bench(game(20.0, jitterNs = 5_000_000, streamNs = 16_683_350) { fps.toDouble() }, target)
            assertNull(bench.play())
            assertInOrder(bench)
            assertEquals("$fps", target.toDouble(), bench.rate(), target * 0.02)
            assertTrue("$fps ${bench.evenShare(bench.settled(), target.toDouble())}", bench.evenShare(bench.settled(), target.toDouble()) > 0.97)
        }
    }

    @Test
    fun aFasterScreenKeepsTheChosenTarget() {
        val bench = bench(game(8.0) { 40.0 }, 60, hz = 120.0)
        assertNull(bench.play())
        assertEquals(60.0, bench.rate(), 0.5)
        assertTrue(bench.evenShare(bench.settled(), 60.0) > 0.99)
    }

    @Test
    fun aSlowScreenLimitsTheTarget() {
        val bench = bench(game(8.0) { 30.0 }, 120, hz = 60.0)
        assertNull(bench.play())
        assertEquals(60.0, bench.rate(), 0.5)
    }

    @Test
    fun aSlowGpuLowersTheCountAndRecovers() {
        val second = 1_000_000_000L
        val bench = bench(game(40.0) { 30.0 }, 120, costNs = { t -> if (t in 5 * second..12 * second) 13_000_000L else 2_000_000L })
        assertNull(bench.play())
        assertEquals(120.0, bench.rate(bench.settled(2 * second, 5 * second)), 1.0)
        val slow = bench.settled(8 * second, 10 * second)
        assertEquals(60.0, bench.rate(slow), 6.0)
        assertTrue("${bench.evenShare(slow, 60.0)}", bench.evenShare(slow, 60.0) > 0.9)
        assertTrue(bench.budgets.min() >= 1)
        assertEquals(120.0, bench.rate(bench.settled(32 * second)), 1.5)
    }

    @Test
    fun aGpuThatNeverKeepsUpEndsInPlainVideo() {
        val bench = bench(game(120.0) { 60.0 }, 120, costNs = { 30_000_000L })
        assertEquals(FrameGenStop.OVERRUN, bench.play())
        assertEquals(0, bench.budgets.min())
        assertTrue("${bench.attempts}", bench.attempts < 60)
    }

    @Test
    fun aSingleSlowFrameChangesNothing() {
        val bench = bench(game(10.0) { 60.0 }, 120, costNs = { t -> if (t in 5_000_000_000L..5_016_000_000L) 60_000_000L else 2_000_000L })
        assertNull(bench.play())
        assertEquals(FrameGenGuard.MOST, bench.budgets.min())
        assertTrue(bench.rate() > 118)
    }

    @Test
    fun cutsAreNeverBlended() {
        val bench = bench(game(6.0, cutAt = 90) { 30.0 }, 120)
        assertNull(bench.play())
        assertFalse(bench.shown.any { it.generated && it.source == 90 })
        assertTrue(bench.shown.any { !it.generated && it.source == 90 })
        assertTrue(bench.shown.count { it.generated && it.source == 92 } == 3)
        assertInOrder(bench)
    }

    @Test
    fun stallsRestartWithARealFrame() {
        val frames = game(6.0) { 30.0 }.map { if (it.index >= 90) Arrival(it.index, it.at + 500_000_000L, it.content, it.same) else it }
        val bench = bench(frames, 60)
        assertNull(bench.play())
        assertFalse(bench.shown.any { it.generated && it.source == 90 })
        assertTrue(bench.shown.any { it.generated && it.source == 100 })
    }

    @Test
    fun aStillPictureIsStillRefreshed() {
        val bench = bench(game(3.0) { 0.01 }, 120)
        assertNull(bench.play())
        assertEquals(0, bench.attempts)
        assertTrue("${bench.shown.size}", bench.shown.size in 20..26)
    }

    @Test
    fun oneSkippedStreamFrameDoesNotStartGeneration() {
        val bench = bench(game(8.0) { 60.0 }.filter { it.index % 97 != 50 }, 60)
        assertNull(bench.play())
        assertEquals(0, bench.attempts)
    }

    @Test
    fun heatAndErrorsStop() {
        val hot = bench(game(1.0) { 60.0 }, 120)
        hot.guard.heat = FrameGenGuard.SEVERE_HEAT
        assertEquals(FrameGenStop.HEAT, hot.play())
        val broken = bench(game(1.0) { 60.0 }, 120)
        broken.failNext = true
        assertEquals(FrameGenStop.ERROR, broken.play())
        val silent = bench(game(1.0) { 60.0 }, 120)
        silent.silent = true
        assertEquals(FrameGenStop.ERROR, silent.play())
    }

    @Test
    fun untimedScreensWaitForTheirTurn() {
        for ((fps, target) in listOf(20 to 60, 45 to 60, 60 to 120, 30 to 120)) {
            val bench = bench(game(8.0) { fps.toDouble() }, target, timed = false)
            assertNull(bench.play())
            assertInOrder(bench)
            assertEquals("$fps", target.toDouble(), bench.rate(), target * 0.02)
            assertTrue("$fps early", bench.early.average() < 0.02)
        }
    }

    @Test
    fun onlyOffersTargetsTheScreenShowsEvenly() {
        val sixty = ScreenMode(1, 1080, 2400, 60f)
        val ninety = ScreenMode(2, 1080, 2400, 90f)
        val fast = ScreenMode(3, 1080, 2400, 120.00001f)
        val gaming = ScreenMode(4, 1080, 2400, 144f)
        val larger = ScreenMode(5, 1440, 3200, 120f)
        assertEquals(listOf(60), DisplayRate.targets(listOf(sixty, larger), sixty))
        assertEquals(listOf(60, 90, 120), DisplayRate.targets(listOf(sixty, ninety, fast), sixty))
        assertEquals(listOf(60, 120), DisplayRate.targets(listOf(fast), fast))
        assertEquals(listOf(60, 144), DisplayRate.targets(listOf(sixty, gaming), sixty))
        assertEquals(sixty, DisplayRate.pick(listOf(sixty, ninety, fast), fast, 60))
        assertEquals(fast, DisplayRate.pick(listOf(ninety, gaming, fast, larger), ninety, 60))
        assertEquals(ninety, DisplayRate.pick(listOf(sixty, ninety, fast), sixty, 90))
        assertEquals(gaming, DisplayRate.pick(listOf(sixty, gaming), sixty, 120))
        assertNull(DisplayRate.pick(listOf(sixty, larger), sixty, 120))
    }

    private companion object {
        const val STREAM_NS = 16_666_667L
        const val START_NS = 5_000_000_000L
        const val PHASE_NS = 4_999_123_456L
        const val CONVERT_NS = 1_000_000L
    }
}
