package dev.ps5tools.remote.ui

import android.net.Uri
import android.os.SystemClock
import android.view.Surface
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import dev.ps5tools.remote.App
import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.ConsoleProbe
import dev.ps5tools.remote.data.LosslessState
import dev.ps5tools.remote.data.StreamReason
import dev.ps5tools.remote.play.FeedbackMix
import dev.ps5tools.remote.play.FeedbackOutput
import dev.ps5tools.remote.play.FrameGenerator
import dev.ps5tools.remote.play.HardPad
import dev.ps5tools.remote.play.NativePad
import dev.ps5tools.remote.play.PadConfig
import dev.ps5tools.remote.play.PadInput
import dev.ps5tools.remote.play.PadState
import dev.ps5tools.remote.play.RpPlayer
import dev.ps5tools.remote.play.StreamListener
import java.util.concurrent.atomic.AtomicInteger
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

enum class PlayStage { CONNECTING, RUNNING, ENDED, FAILED }

data class PlayUi(val name: String = "", val stage: PlayStage = PlayStage.CONNECTING, val message: Int? = null)

class PlayViewModel(private val app: App, private val consoleId: String) : ViewModel() {
    private val _ui = MutableStateFlow(PlayUi())
    val ui: StateFlow<PlayUi> = _ui.asStateFlow()
    val pad: StateFlow<PadConfig?> = app.store.pad.stateIn(viewModelScope, SharingStarted.Eagerly, null)
    val frameGenSupported = FrameGenerator.supported(app)
    val lossless: StateFlow<LosslessState> = app.lossless.state
    private val frameGenBlocked = MutableStateFlow(false)
    private val _frameGenTargets = MutableStateFlow(emptyList<Int>())
    val frameGenTargets: StateFlow<List<Int>> = _frameGenTargets.asStateFlow()
    val frameGenTarget: StateFlow<Int> = combine(app.store.frameGenTarget, _frameGenTargets, lossless) { target, offered, file ->
        if (file.ready) offered.lastOrNull { it <= target } ?: 0 else 0
    }.stateIn(viewModelScope, SharingStarted.Eagerly, 0)
    val generating: StateFlow<Int> = combine(frameGenTarget, frameGenBlocked) { target, blocked -> if (blocked || !frameGenSupported) 0 else target }
        .stateIn(viewModelScope, SharingStarted.Eagerly, 0)
    private val padLock = Any()
    private var handle = 0L
    @Volatile private var attempt = 0
    private var generator: FrameGenerator? = null
    private var displayId = 0
    @Volatile private var surface: Surface? = null
    private var touch = PadState()
    private var hard = HardPad()
    private var sent = NativePad()
    private val feedback = FeedbackOutput(app)
    private var feedbackJob: Job? = null

    init {
        viewModelScope.launch {
            app.store.console(consoleId)?.let { c -> _ui.update { it.copy(name = c.name) } }
        }
        viewModelScope.launch(Dispatchers.IO) {
            generating.drop(1).collect { target ->
                app.play.hold(this@PlayViewModel) {
                    stopFrameGen()
                    if (target > 0) startFrameGen()
                }
            }
        }
    }

    fun attach(s: Surface, display: Int) {
        surface = s
        displayId = display
        frameGenBlocked.value = false
        start()
    }

    fun detach() {
        surface = null
        cancelOpen()
        viewModelScope.launch(Dispatchers.IO) {
            app.play.hold(this@PlayViewModel) { if (surface == null) shut() }
        }
    }

    fun retry() = start()

    fun savePad(config: PadConfig) {
        viewModelScope.launch { app.store.savePad(config) }
    }

    fun offerFrameGen(targets: List<Int>) {
        _frameGenTargets.value = targets
    }

    fun setFrameGen(target: Int) {
        frameGenBlocked.value = false
        viewModelScope.launch { app.store.setFrameGenTarget(target) }
    }

    fun importLossless(file: Uri) = app.lossless.import(app.contentResolver, file)

    fun touch(p: PadState) {
        touch = p
        if (p != PadState()) feedback.device = FeedbackMix.PHONE
        push()
    }

    fun gamepad(deviceId: Int) {
        feedback.device = deviceId
    }

    fun hard(update: (HardPad) -> HardPad?): Boolean {
        val next = update(hard) ?: return false
        hard = next
        push()
        return true
    }

    private fun push() {
        val pad = PadInput.combine(touch, hard)
        if (pad == sent) return
        sent = pad
        synchronized(padLock) {
            if (handle != 0L) RpPlayer.nativeStreamPad(handle, pad.buttons, pad.lx, pad.ly, pad.rx, pad.ry, pad.l2, pad.r2)
        }
    }

    private fun start() {
        val s = surface ?: return
        _ui.update { it.copy(stage = PlayStage.CONNECTING, message = null) }
        viewModelScope.launch(Dispatchers.IO) {
            app.play.take(this@PlayViewModel, ::shut) {
                close()
                if (surface !== s) return@take
                val console = app.store.console(consoleId)
                val keys = console?.rp
                if (keys == null) {
                    fail(R.string.play_failed)
                    return@take
                }
                val lan = console.lanIp?.takeIf { ConsoleProbe.discover(it, console.httpPort, LAN_PROBE_MS) != null }
                val peer = console.tailnetIp
                val viaTailnet = lan == null && peer != null && app.tailnet.mapRemotePlay(peer)
                val host = lan ?: if (viaTailnet) LOOPBACK else console.lanIp
                if (host == null) {
                    fail(R.string.play_failed)
                    return@take
                }
                val reason = arrayOfNulls<String>(1)
                val id = attempts.incrementAndGet()
                attempt = id
                if (surface !== s) return@take
                val h = RpPlayer.nativeStreamOpen(
                    host, keys.registKey, keys.rpKey, WIDTH, HEIGHT, FPS, if (viaTailnet) TAILNET_KBPS else KBPS, CODEC_H264,
                    if (viaTailnet) TAILNET_MTU else 0, true, s,
                    id, StreamListener { state, _ -> onState(id, state) }, reason,
                )
                if (surface !== s) {
                    if (h != 0L) RpPlayer.nativeStreamClose(h)
                    return@take
                }
                if (h == 0L) {
                    fail(failureOf(reason[0]))
                    return@take
                }
                synchronized(padLock) { handle = h }
                sent = NativePad()
                push()
                startFeedback()
                _ui.update { it.copy(stage = PlayStage.RUNNING, message = null) }
                if (generating.value > 0) startFrameGen()
            }
        }
    }

    private fun startFrameGen() {
        val s = surface ?: return
        val target = generating.value
        synchronized(padLock) {
            if (target == 0 || handle == 0L || generator != null) return
            generator = FrameGenerator(app, s, displayId, WIDTH, HEIGHT, FPS, target, app.lossless.shaders, ::sendVideoTo, ::onFrameGenStopped).also { it.start() }
        }
    }

    private fun stopFrameGen() {
        val g = synchronized(padLock) { generator.also { generator = null } } ?: return
        val direct = g.halt(restore = true)
        g.release()
        if (!direct && surface != null) start()
    }

    private fun sendVideoTo(target: Surface): Boolean = synchronized(padLock) {
        handle != 0L && RpPlayer.nativeStreamSurface(handle, target)
    }

    private fun onFrameGenStopped() {
        frameGenBlocked.value = true
    }

    private fun startFeedback() {
        feedbackJob?.cancel()
        feedbackJob = viewModelScope.launch(Dispatchers.Default) {
            feedback.prepare()
            val levels = IntArray(4)
            val triggers = ByteArray(FeedbackMix.TRIGGER_BYTES)
            try {
                while (isActive) {
                    val seq = synchronized(padLock) {
                        if (handle == 0L) null else RpPlayer.nativeStreamFeedback(handle, levels, triggers)
                    } ?: break
                    feedback.rumble(FeedbackMix.mix(levels), SystemClock.uptimeMillis())
                    feedback.triggers(seq, triggers)
                    delay(FEEDBACK_MS)
                }
            } finally {
                feedback.stop()
            }
        }
    }

    private fun onState(id: Int, state: Int) {
        if (state != STATE_ENDED && state != STATE_FAILED) return
        app.scope.launch(Dispatchers.IO) {
            app.play.hold(this@PlayViewModel) {
                if (id != attempt) return@hold
                _ui.update {
                    if (it.stage != PlayStage.RUNNING) it
                    else if (state == STATE_ENDED) it.copy(stage = PlayStage.ENDED, message = R.string.play_ended)
                    else it.copy(stage = PlayStage.FAILED, message = R.string.play_lost)
                }
                close()
            }
        }
    }

    private fun cancelOpen() {
        if (attempt != 0) RpPlayer.nativeStreamCancel(attempt)
    }

    private fun fail(message: Int) {
        _ui.update { it.copy(stage = PlayStage.FAILED, message = message) }
    }

    private fun close() {
        val (h, g) = synchronized(padLock) { (handle to generator).also { handle = 0L; generator = null } }
        g?.halt(restore = false)
        if (h != 0L) RpPlayer.nativeStreamClose(h)
        g?.release()
    }

    private suspend fun shut() {
        close()
        app.tailnet.unmapRemotePlay()
    }

    override fun onCleared() {
        surface = null
        cancelOpen()
        feedbackJob?.cancel()
        feedback.release()
        app.scope.launch(Dispatchers.IO) { app.play.leave(this@PlayViewModel) }
    }

    companion object {
        const val WIDTH = 1280
        const val HEIGHT = 720
        const val FPS = 60
        const val KBPS = 10_000
        const val CODEC_H264 = 1
        private val attempts = AtomicInteger()
        private const val TAILNET_KBPS = 6_000
        private const val TAILNET_MTU = 1234
        private const val LAN_PROBE_MS = 1_500
        private const val LOOPBACK = "127.0.0.1"
        private const val STATE_ENDED = 3
        private const val STATE_FAILED = 4
        private const val FEEDBACK_MS = 16L

        fun failureOf(reason: String?): Int = when {
            reason == null -> R.string.play_failed
            reason == "decoder" -> R.string.play_decoder
            StreamReason.inUse(reason) -> R.string.pair_in_use
            else -> R.string.play_failed
        }
    }
}
