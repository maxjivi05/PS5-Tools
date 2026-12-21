package dev.ps5tools.remote

import dev.ps5tools.remote.play.DisplayRate
import dev.ps5tools.remote.play.FrameGenClock
import dev.ps5tools.remote.play.FrameGenEngine
import dev.ps5tools.remote.play.FrameGenGuard
import dev.ps5tools.remote.play.FrameGenLoop
import dev.ps5tools.remote.play.FrameGenPacer
import dev.ps5tools.remote.play.FrameGenStop
import dev.ps5tools.remote.play.ScreenMode
import kotlin.random.Random
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class FrameGenTest {
    private class Shown(val generated: Boolean, val at: Long, val source: Int, val arrived: Long)

    private class Arrival(val index: Int, val at: Long, val same: Boolean = false, val cut: Boolean = false)

    private class Bench(
        private val arrivals: List<Arrival>,
        hz: Double,
        private val costNs: (Int) -> Long = { 2_000_000L },
        override val timed: Boolean = true,
    ) : FrameGenEngine, FrameGenClock {
        val refreshNs = (1e9 / hz).toLong()
        val shown = mutableListOf<Shown>()
        val guard = FrameGenGuard()
        val pacer = FrameGenPacer(STREAM_NS).also { it.display(refreshNs, PHASE_NS) }
        var failNext = false
        var silent = false
        var attempts = 0
        private var time = arrivals.first().at
        private var at = 0
        private var current: Arrival? = null
        private var incoming: Arrival? = null

        override fun now() = time

        override fun sleep(ns: Long) {
            if (ns > 0) time += ns
        }

        override fun next(timeoutMs: Int, timing: LongArray, change: FloatArray): Int {
            if (failNext) return 3
            if (silent) {
                time += timeoutMs * 1_000_000L
                return FrameGenEngine.NONE
            }
            val arrival = arrivals.getOrNull(at) ?: return FrameGenEngine.NONE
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
            current = incoming
        }

        override fun generate(timeoutNs: Long): Int {
            val cost = costNs(attempts++)
            time += minOf(cost, maxOf(0L, timeoutNs))
            return if (cost > timeoutNs) FrameGenEngine.LATE else FrameGenEngine.OK
        }

        override fun present(generated: Boolean, atNs: Long): Int {
            shown += Shown(generated, atNs + refreshNs / 2, current!!.index, current!!.at + CONVERT_NS)
            return FrameGenEngine.OK
        }

        fun play(): FrameGenStop? {
            val loop = FrameGenLoop(this, pacer, guard, this)
            while (at < arrivals.size || failNext) loop.step()?.let { return it }
            return guard.verdict()
        }

        fun refreshes() = shown.map { Math.round((it.at - PHASE_NS).toDouble() / refreshNs) }

        fun addedDelays() = shown.filter { !it.generated }.map { it.at - (it.arrived + refreshNs) }
    }

    private fun stream(count: Int, uniqueEvery: Int = 1, jitterNs: Long = 0, streamNs: Long = STREAM_NS): List<Arrival> {
        val random = Random(7)
        return List(count) { i ->
            Arrival(i, START_NS + i * streamNs + if (jitterNs > 0) random.nextLong(jitterNs) else 0, same = i % uniqueEvery != 0)
        }
    }

    private fun assertDistinctInOrder(bench: Bench) {
        bench.refreshes().zipWithNext().forEach { (a, b) -> assertTrue("$a then $b", b > a) }
    }

    @Test
    fun sixtyBecomesOneTwentyWithEvenSteps() {
        val bench = Bench(stream(600), 120.0)
        assertNull(bench.play())
        val settled = bench.refreshes().drop(20)
        assertEquals(1f, settled.zipWithNext().count { (a, b) -> b - a == 1L } / (settled.size - 1f), 0.01f)
        assertTrue(bench.shown.count { it.generated } >= 597)
        assertTrue(bench.addedDelays().drop(20).all { it <= STREAM_NS })
        assertDistinctInOrder(bench)
    }

    @Test
    fun thirtyBecomesSixtyOnASixtyHertzScreen() {
        val bench = Bench(stream(600, uniqueEvery = 2), 60.0)
        assertNull(bench.play())
        assertEquals(300, bench.shown.count { !it.generated })
        assertTrue(bench.shown.count { it.generated } >= 297)
        assertTrue(bench.refreshes().drop(20).zipWithNext().all { (a, b) -> b - a == 1L })
    }

    @Test
    fun plainFramesWhenTheScreenCannotShowMore() {
        val bench = Bench(stream(300), 60.0)
        assertNull(bench.play())
        assertEquals(0, bench.shown.count { it.generated })
        assertEquals(300, bench.shown.size)
        assertTrue(bench.addedDelays().all { it <= 2 * bench.refreshNs })
    }

    @Test
    fun neverAddsMoreThanOneSourceFrame() {
        listOf(120.0 to 1, 60.0 to 2, 120.0 to 2, 144.0 to 1, 90.0 to 2).forEach { (hz, unique) ->
            val bench = Bench(stream(900, uniqueEvery = unique, jitterNs = 6_000_000, streamNs = 16_683_350), hz)
            assertNull(bench.play())
            val limit = unique * STREAM_NS + bench.refreshNs
            val worst = bench.addedDelays().max()
            assertTrue("$hz Hz worst ${worst / 1e6} ms", worst <= limit)
            assertDistinctInOrder(bench)
        }
    }

    @Test
    fun jitterKeepsMostGeneratedFrames() {
        val bench = Bench(stream(900, jitterNs = 4_000_000, streamNs = 16_683_350), 120.0)
        assertNull(bench.play())
        assertTrue("${bench.shown.count { it.generated }}", bench.shown.count { it.generated } > 850)
    }

    @Test
    fun lateGeneratedFramesAreDroppedAndRealOnesKept() {
        val bench = Bench(stream(300), 120.0, costNs = { if (it % 10 == 9) 40_000_000L else 2_000_000L })
        assertNull(bench.play())
        assertEquals((0 until 300).toList(), bench.shown.filter { !it.generated }.map { it.source })
        assertTrue(bench.shown.count { it.generated } < 299)
    }

    @Test
    fun cutsAndStallsShowRealFrames() {
        val frames = stream(60).map { if (it.index == 30) Arrival(30, it.at, cut = true) else it }.map {
            if (it.index >= 45) Arrival(it.index, it.at + 500_000_000L) else it
        }
        val bench = Bench(frames, 120.0)
        assertNull(bench.play())
        assertFalse(bench.shown.any { it.generated && (it.source == 30 || it.source == 45) })
        assertTrue(bench.shown.any { it.generated && it.source == 31 })
        assertTrue(bench.shown.any { it.generated && it.source == 47 })
    }

    @Test
    fun aStillPictureIsStillRefreshed() {
        val bench = Bench(stream(120, uniqueEvery = 1000), 120.0)
        assertNull(bench.play())
        assertEquals(0, bench.shown.count { it.generated })
        assertTrue(bench.shown.size in 28..32)
    }

    @Test
    fun sustainedOverrunStops() {
        val bench = Bench(stream(600), 120.0, costNs = { 30_000_000L })
        assertEquals(FrameGenStop.OVERRUN, bench.play())
    }

    @Test
    fun aSingleSlowFrameDoesNotStop() {
        val bench = Bench(stream(600), 120.0, costNs = { if (it == 100) 60_000_000L else 2_000_000L })
        assertNull(bench.play())
        assertTrue(bench.shown.count { it.generated } > 550)
    }

    @Test
    fun heatAndErrorsStop() {
        val hot = Bench(stream(10), 120.0)
        hot.guard.heat = FrameGenGuard.SEVERE_HEAT
        assertEquals(FrameGenStop.HEAT, hot.play())
        val broken = Bench(stream(10), 120.0)
        broken.failNext = true
        assertEquals(FrameGenStop.ERROR, broken.play())
    }

    @Test
    fun aDecoderThatNeverArrivesStops() {
        val bench = Bench(stream(1), 120.0)
        bench.silent = true
        assertEquals(FrameGenStop.ERROR, bench.play())
    }

    @Test
    fun untimedScreensWaitForTheirTurn() {
        val bench = Bench(stream(300, uniqueEvery = 2), 120.0, timed = false)
        assertNull(bench.play())
        assertTrue(bench.shown.count { it.generated } > 140)
        assertDistinctInOrder(bench)
    }

    @Test
    fun picksAnEvenDoubleAtTheSameSize() {
        val sixty = ScreenMode(1, 1080, 2400, 60f)
        val ninety = ScreenMode(2, 1080, 2400, 90f)
        val fast = ScreenMode(3, 1080, 2400, 120.00001f)
        val gaming = ScreenMode(4, 1080, 2400, 144f)
        val larger = ScreenMode(5, 1440, 3200, 120f)
        assertEquals(fast, DisplayRate.pick(listOf(sixty, ninety, gaming, fast, larger), sixty, 60))
        assertEquals(gaming, DisplayRate.pick(listOf(sixty, ninety, gaming), sixty, 60))
        assertNull(DisplayRate.pick(listOf(sixty, ninety, larger), sixty, 60))
    }

    private companion object {
        const val STREAM_NS = 16_666_666L
        const val START_NS = 5_000_000_000L
        const val PHASE_NS = 4_999_123_456L
        const val CONVERT_NS = 1_000_000L
    }
}
