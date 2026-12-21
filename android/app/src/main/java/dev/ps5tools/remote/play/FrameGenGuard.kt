package dev.ps5tools.remote.play

enum class FrameGenStop { UNSUPPORTED, ERROR, OVERRUN, HEAT }

class FrameGenGuard {
    private val recent = BooleanArray(WINDOW)
    private var at = 0
    private var late = 0

    @Volatile
    var heat = 0

    fun attempt(missed: Boolean) {
        if (recent[at]) late--
        recent[at] = missed
        if (missed) late++
        at = (at + 1) % WINDOW
    }

    fun verdict(): FrameGenStop? = when {
        heat >= SEVERE_HEAT -> FrameGenStop.HEAT
        late >= MOST_LATE -> FrameGenStop.OVERRUN
        else -> null
    }

    companion object {
        const val WINDOW = 120
        const val MOST_LATE = 60
        const val SEVERE_HEAT = 3
    }
}
