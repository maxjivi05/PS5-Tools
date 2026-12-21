package dev.ps5tools.remote.play

interface FrameGenEngine {
    val timed: Boolean

    fun next(timeoutMs: Int, timing: LongArray, change: FloatArray): Int

    fun accept()

    fun generate(timeoutNs: Long): Int

    fun present(generated: Boolean, atNs: Long): Int

    companion object {
        const val NONE = 0
        const val FRAME = 1
        const val RESIZED = 2
        const val OK = 0
        const val LATE = 1
        const val FAILED = 2
    }
}

interface FrameGenClock {
    fun now(): Long

    fun sleep(ns: Long)
}

class FrameGenLoop(
    private val engine: FrameGenEngine,
    private val pacer: FrameGenPacer,
    private val guard: FrameGenGuard,
    private val clock: FrameGenClock,
) {
    private val timing = LongArray(2)
    private val change = FloatArray(3)
    private val began = clock.now()
    private var seen = false

    fun step(): FrameGenStop? {
        guard.verdict()?.let { return it }
        when (engine.next(WAIT_MS, timing, change)) {
            FrameGenEngine.NONE -> return if (!seen && clock.now() - began > FIRST_FRAME_NS) FrameGenStop.ERROR else null
            FrameGenEngine.FRAME -> Unit
            FrameGenEngine.RESIZED -> pacer.reset()
            else -> return FrameGenStop.ERROR
        }
        seen = true
        val plan = pacer.next(SourceFrame(timing[0], clock.now(), timing[1].toInt(), change[0], change[1], change[2]))
        if (!plan.show) return null
        engine.accept()
        if (plan.overBudget) guard.attempt(true)
        if (plan.generate && !generated(plan)) return FrameGenStop.ERROR
        return if (present(false, plan.realAt)) null else FrameGenStop.ERROR
    }

    private fun generated(plan: PacePlan): Boolean {
        val began = clock.now()
        val result = engine.generate(plan.generatedBy - began)
        val ended = clock.now()
        if (result != FrameGenEngine.OK && result != FrameGenEngine.LATE) return false
        pacer.cost(ended - began)
        val missed = result == FrameGenEngine.LATE || ended > plan.generatedBy
        guard.attempt(missed)
        return missed || present(true, plan.generatedAt)
    }

    private fun present(generated: Boolean, atNs: Long): Boolean {
        if (!engine.timed) clock.sleep(atNs - clock.now() - UNTIMED_LEAD_NS)
        return engine.present(generated, atNs) != FrameGenEngine.FAILED
    }

    companion object {
        const val WAIT_MS = 20
        const val FIRST_FRAME_NS = 1_500_000_000L
        const val UNTIMED_LEAD_NS = 6_000_000L
    }
}
