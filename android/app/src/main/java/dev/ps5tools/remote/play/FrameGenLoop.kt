package dev.ps5tools.remote.play

interface FrameGenEngine {
    val timed: Boolean

    fun next(timeoutMs: Int, timing: LongArray, change: FloatArray): Int

    fun accept()

    fun generate(phase: Float, timeoutNs: Long): Int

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
    private val steps = ArrayDeque<PaceStep>()
    private val began = clock.now()
    private var seen = false
    private var ready = false
    private var fresh = false
    private var inUse = 0

    fun step(): FrameGenStop? {
        guard.verdict()?.let { return it }
        val dueNs = prepare() ?: return FrameGenStop.ERROR
        if (dueNs <= clock.now()) return if (showNext()) null else FrameGenStop.ERROR
        val waitMs = if (steps.isEmpty()) WAIT_MS else ((dueNs - clock.now()) / 1_000_000L).toInt().coerceIn(0, WAIT_MS)
        when (engine.next(waitMs, timing, change)) {
            FrameGenEngine.NONE -> {
                if (!seen && clock.now() - began > FIRST_FRAME_NS) return FrameGenStop.ERROR
                if (waitMs == 0) clock.sleep(dueNs - clock.now())
                return null
            }
            FrameGenEngine.FRAME -> Unit
            FrameGenEngine.RESIZED -> {
                pacer.reset()
                steps.clear()
                ready = false
            }
            else -> return FrameGenStop.ERROR
        }
        seen = true
        val now = clock.now()
        guard.tick(now)
        val plan = pacer.next(SourceFrame(timing[0], now, timing[1].toInt(), change[0], change[1], change[2]), guard.most)
        if (!plan.show) return null
        while (steps.isNotEmpty()) {
            val due = prepare() ?: return FrameGenStop.ERROR
            if (steps.isEmpty()) break
            clock.sleep(due - clock.now())
            if (!showNext()) return FrameGenStop.ERROR
        }
        engine.accept()
        steps += plan.steps
        fresh = true
        inUse = plan.generated
        if (plan.overBudget) guard.attempt(true, inUse, now)
        return null
    }

    private fun prepare(): Long? {
        while (true) {
            val step = steps.firstOrNull() ?: return Long.MAX_VALUE
            if (!step.real && !ready) {
                if (!generated(step)) return null
                if (!ready) continue
            }
            return step.atNs - if (engine.timed) TIMED_LEAD_NS else UNTIMED_LEAD_NS
        }
    }

    private fun generated(step: PaceStep): Boolean {
        val began = clock.now()
        val result = engine.generate(step.phase, step.byNs - began)
        val ended = clock.now()
        if (result != FrameGenEngine.OK && result != FrameGenEngine.LATE) return false
        pacer.cost(ended - began, fresh)
        fresh = false
        ready = result == FrameGenEngine.OK && ended <= step.byNs
        guard.attempt(!ready, inUse, ended)
        if (!ready) steps.removeFirst()
        return true
    }

    private fun showNext(): Boolean {
        val step = steps.removeFirst()
        ready = false
        return engine.present(!step.real, step.atNs) != FrameGenEngine.FAILED
    }

    companion object {
        const val WAIT_MS = 20
        const val FIRST_FRAME_NS = 1_500_000_000L
        const val UNTIMED_LEAD_NS = 6_000_000L
        const val TIMED_LEAD_NS = 40_000_000L
    }
}
