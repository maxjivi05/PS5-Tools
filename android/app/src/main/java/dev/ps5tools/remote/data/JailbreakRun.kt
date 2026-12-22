package dev.ps5tools.remote.data

import dev.ps5tools.remote.play.NativeButton
import dev.ps5tools.remote.play.Screen
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.withContext

enum class JailbreakStage { WAKING, RESTING, CONNECTING, FINDING, STARTING, JAILBREAKING }

enum class JailbreakFailure {
    UNREACHABLE, NO_WAKE, NO_REST, NOT_SIGNED_IN, IN_USE, LOGIN_PIN, NO_DECODER, NO_STREAM, NO_PICTURE, NO_TILE, NO_PAGE, NOT_STARTED
}

sealed interface JailbreakResult {
    data object ToolsUp : JailbreakResult
    data object LoaderUp : JailbreakResult
    data class Failed(val reason: JailbreakFailure) : JailbreakResult
}

interface JailbreakPort {
    suspend fun power(): Power
    suspend fun toolsUp(): Boolean
    suspend fun loaderUp(): Boolean
    suspend fun wake()
    suspend fun rest(): Boolean
    suspend fun confirmRest()
    suspend fun connect(): String?
    suspend fun press(button: Int, holdMs: Long)
    suspend fun screen(): Screen?
    suspend fun disconnect()
    suspend fun sleep(ms: Long)
    fun now(): Long
}

class JailbreakRun(private val port: JailbreakPort, private val onStage: (JailbreakStage) -> Unit) {
    private class Stop(val reason: JailbreakFailure) : Exception()

    suspend fun run(): JailbreakResult = try {
        start()
    } catch (e: Stop) {
        JailbreakResult.Failed(e.reason)
    } finally {
        withContext(NonCancellable) { port.disconnect() }
    }

    private suspend fun start(): JailbreakResult {
        up()?.let { return it }
        when (power()) {
            Power.UNREACHABLE -> fail(JailbreakFailure.UNREACHABLE)
            Power.REST -> {
                wake()
                awaitUp(RETURN_MS)?.let { return it }
            }
            Power.AWAKE -> {}
        }
        connect()?.let { return it }
        find()
        openLauncher()
        return jailbreak()
    }

    private fun fail(reason: JailbreakFailure): Nothing = throw Stop(reason)

    private suspend fun up(): JailbreakResult? {
        if (port.toolsUp()) return JailbreakResult.ToolsUp
        if (!port.loaderUp()) return null
        val tools = poll(AUTOLOAD_MS) { true.takeIf { port.toolsUp() } }
        return if (tools == true) JailbreakResult.ToolsUp else JailbreakResult.LoaderUp
    }

    private suspend fun awaitUp(timeoutMs: Long): JailbreakResult? = poll(timeoutMs) { up() }

    private suspend fun <T : Any> poll(timeoutMs: Long, stepMs: Long = POLL_MS, check: suspend () -> T?): T? {
        val until = port.now() + timeoutMs
        while (true) {
            check()?.let { return it }
            if (port.now() >= until) return null
            port.sleep(stepMs)
        }
    }

    private suspend fun power(): Power {
        repeat(PROBES - 1) {
            val power = port.power()
            if (power != Power.UNREACHABLE) return power
        }
        return port.power()
    }

    private suspend fun wake() {
        onStage(JailbreakStage.WAKING)
        var sentAt: Long? = null
        poll(WAKE_MS) {
            if (sentAt?.let { port.now() - it >= WAKE_RETRY_MS } != false) {
                port.wake()
                sentAt = port.now()
            }
            true.takeIf { port.power() == Power.AWAKE }
        } ?: fail(JailbreakFailure.NO_WAKE)
    }

    private suspend fun rest() {
        onStage(JailbreakStage.RESTING)
        if (!port.rest()) {
            port.sleep(RETRY_MS)
            if (!port.rest()) fail(JailbreakFailure.NO_REST)
        }
        poll(REST_MS) { true.takeIf { port.power() == Power.REST } } ?: fail(JailbreakFailure.NO_REST)
        port.sleep(REST_SETTLE_MS)
    }

    private suspend fun connect(): JailbreakResult? {
        var rested = false
        var tries = 0
        while (true) {
            onStage(JailbreakStage.CONNECTING)
            val reason = port.connect() ?: return null
            when {
                reason == "session" -> {
                    if (rested) fail(JailbreakFailure.NOT_SIGNED_IN)
                    port.confirmRest()
                    rested = true
                    tries = 0
                    rest()
                    wake()
                    port.sleep(WAKE_SETTLE_MS)
                }
                StreamReason.inUse(reason) -> fail(JailbreakFailure.IN_USE)
                reason == "login_pin" -> fail(JailbreakFailure.LOGIN_PIN)
                reason == "decoder" -> fail(JailbreakFailure.NO_DECODER)
                ++tries >= CONNECT_TRIES -> fail(JailbreakFailure.NO_STREAM)
                else -> port.sleep(RETRY_MS)
            }
            up()?.let { return it }
        }
    }

    private suspend fun look(): Screen = poll(PICTURE_MS) { port.screen() } ?: fail(JailbreakFailure.NO_PICTURE)

    private suspend fun press(button: Int, holdMs: Long = PRESS_MS, settleMs: Long = MOVE_MS) {
        port.press(button, holdMs)
        port.sleep(settleMs)
    }

    private suspend fun onTile(screen: Screen): Boolean {
        if (!screen.tile) return false
        port.sleep(MOVE_MS)
        return look().tile
    }

    private suspend fun find() {
        onStage(JailbreakStage.FINDING)
        press(NativeButton.PS, HOME_HOLD_MS, HOME_MS)
        press(NativeButton.L1)
        press(NativeButton.R1, settleMs = TAB_MS)
        if (onTile(look()) || walk(NativeButton.LEFT) || walk(NativeButton.RIGHT)) return
        fail(JailbreakFailure.NO_TILE)
    }

    private suspend fun walk(button: Int): Boolean {
        var last = look()
        var still = 0
        repeat(MOVES) {
            press(button)
            val screen = look()
            if (onTile(screen)) return true
            still = if (screen.sameRow(last)) still + 1 else 0
            if (still == STILL) return false
            last = screen
        }
        return false
    }

    private suspend fun openLauncher() {
        onStage(JailbreakStage.STARTING)
        press(NativeButton.CROSS)
        poll(PAGE_MS) { true.takeIf { port.screen()?.ready == true } } ?: fail(JailbreakFailure.NO_PAGE)
    }

    private suspend fun jailbreak(): JailbreakResult {
        onStage(JailbreakStage.JAILBREAKING)
        press(NativeButton.CROSS)
        var again = AGAIN
        var pressedAt = port.now()
        return poll(JAILBREAK_MS) {
            up() ?: run {
                if (again > 0 && port.now() - pressedAt >= AGAIN_MS && port.screen()?.ready == true) {
                    again--
                    press(NativeButton.CROSS)
                    pressedAt = port.now()
                }
                null
            }
        } ?: fail(JailbreakFailure.NOT_STARTED)
    }

    companion object {
        const val PROBES = 3
        const val POLL_MS = 1_000L
        const val RETURN_MS = 20_000L
        const val AUTOLOAD_MS = 10_000L
        const val WAKE_MS = 60_000L
        const val WAKE_RETRY_MS = 6_000L
        const val WAKE_SETTLE_MS = 6_000L
        const val REST_MS = 60_000L
        const val REST_SETTLE_MS = 8_000L
        const val RETRY_MS = 8_000L
        const val CONNECT_TRIES = 6
        const val PRESS_MS = 100L
        const val MOVE_MS = 700L
        const val HOME_HOLD_MS = 1_200L
        const val HOME_MS = 2_500L
        const val TAB_MS = 1_500L
        const val PICTURE_MS = 8_000L
        const val MOVES = 30
        const val STILL = 2
        const val PAGE_MS = 15_000L
        const val JAILBREAK_MS = 90_000L
        const val AGAIN = 2
        const val AGAIN_MS = 10_000L
    }
}
