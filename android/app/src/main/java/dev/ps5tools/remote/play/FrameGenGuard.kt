package dev.ps5tools.remote.play

enum class FrameGenStop { UNSUPPORTED, ERROR, OVERRUN, HEAT }

class FrameGenGuard {
    private var tries = 0
    private var late = 0
    private var changedNs = 0L
    private var waitNs = FIRST_WAIT_NS
    private var failures = 0
    private var probing = false

    var most = MOST
        private set

    @Volatile
    var heat = 0

    fun attempt(missed: Boolean, inUse: Int, nowNs: Long) {
        tries++
        if (missed) late++
        if (late >= MOST_LATE) return lower(inUse, nowNs)
        if (tries >= WINDOW) forget()
    }

    fun tick(nowNs: Long) {
        if (changedNs == 0L) changedNs = nowNs
        if (probing && nowNs - changedNs > PROVEN_NS && most > 0) {
            probing = false
            failures = 0
            waitNs = FIRST_WAIT_NS
        }
        if (most < MOST && nowNs - changedNs > waitNs) {
            most++
            probing = true
            changedNs = nowNs
            forget()
        }
    }

    private fun lower(inUse: Int, nowNs: Long) {
        if (probing) {
            waitNs = minOf(waitNs * 2, LONGEST_WAIT_NS)
            if (most == 1) failures++
        }
        probing = false
        most = (minOf(most, inUse) - 1).coerceAtLeast(0)
        changedNs = nowNs
        forget()
    }

    private fun forget() {
        tries = 0
        late = 0
    }

    fun verdict(): FrameGenStop? = when {
        heat >= SEVERE_HEAT -> FrameGenStop.HEAT
        failures >= MOST_FAILURES -> FrameGenStop.OVERRUN
        else -> null
    }

    companion object {
        const val MOST = 3
        const val SEVERE_HEAT = 3
        const val WINDOW = 24
        const val MOST_LATE = 6
        const val FIRST_WAIT_NS = 5_000_000_000L
        private const val LONGEST_WAIT_NS = 60_000_000_000L
        private const val PROVEN_NS = 4_000_000_000L
        private const val MOST_FAILURES = 3
    }
}
