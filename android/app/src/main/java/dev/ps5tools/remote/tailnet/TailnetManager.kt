package dev.ps5tools.remote.tailnet

import dev.ps5tools.remote.data.ORBIT_PORT
import java.io.File
import java.nio.file.Files
import java.nio.file.LinkOption
import java.util.concurrent.Executors
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.asCoroutineDispatcher
import kotlinx.coroutines.channels.BufferOverflow
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

data class Lease(val port: Int, val generation: Int)

class TailnetManager(private val stateDir: File, private val hostname: () -> String) {
    private val native = Executors.newSingleThreadExecutor { r ->
        Thread(r, "tailnet-jni").apply { isDaemon = true }
    }.asCoroutineDispatcher()
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)

    private val _status = MutableStateFlow(NodeStatus())
    val status: StateFlow<NodeStatus> = _status.asStateFlow()

    private val _error = MutableStateFlow<Int?>(null)
    val error: StateFlow<Int?> = _error.asStateFlow()

    private val _signedIn = MutableStateFlow(false)
    val signedIn: StateFlow<Boolean> = _signedIn.asStateFlow()

    private val _loginUrls = MutableSharedFlow<String>(extraBufferCapacity = 1, onBufferOverflow = BufferOverflow.DROP_OLDEST)
    val loginUrls: SharedFlow<String> = _loginUrls.asSharedFlow()

    private val _generation = MutableStateFlow(0)
    val generation: StateFlow<Int> = _generation.asStateFlow()

    private val refreshes = Channel<Unit>(Channel.CONFLATED)
    private var running = false
    private var orbitPeer: Int? = null
    private var remotePlayMapped = false
    private val pinned = HashMap<Int, Int>()

    private val sink = TailnetNative.EventSink { type, state, err, text ->
        when (type) {
            TailnetCodes.EV_STATE -> {
                val st = NodeState.of(state)
                _status.update { it.copy(state = st) }
                if (st == NodeState.RUNNING) _error.value = null
            }
            TailnetCodes.EV_LOGIN_URL -> {
                val url = String(text, Charsets.UTF_8)
                _status.update { it.copy(loginUrl = url) }
                _loginUrls.tryEmit(url)
            }
            TailnetCodes.EV_ERROR -> _error.value = err
        }
        refreshes.trySend(Unit)
    }

    init {
        scope.launch {
            while (true) {
                refreshes.receive()
                refreshNow()
                delay(REFRESH_GAP_MS)
            }
        }
        scope.launch {
            while (true) {
                delay(POLL_MS)
                if (_status.value.state != NodeState.STOPPED) refreshes.trySend(Unit)
            }
        }
        scope.launch(native) { _signedIn.value = stateFile().exists() }
    }

    private fun stateFile() = File(stateDir, STATE_FILE)

    private suspend fun refreshNow() = withContext(native) {
        if (!running) return@withContext
        StatusCodec.decode(TailnetNative.nativeStatus())?.let { _status.value = it }
        _signedIn.value = stateFile().exists()
    }

    suspend fun start(): Int = withContext(native) {
        if (running) return@withContext TailnetCodes.OK
        stateDir.mkdirs()
        _error.value = null
        _status.value = NodeStatus(state = NodeState.CONNECTING)
        val r = TailnetNative.nativeStart(stateDir.absolutePath, hostname(), CONTROL_URL, null, sink)
        running = r == TailnetCodes.OK
        if (running) _generation.value++
        if (!running) {
            _error.value = r
            _status.value = NodeStatus()
        }
        refreshes.trySend(Unit)
        r
    }

    suspend fun stop() = withContext(native) { stopLocked() }

    fun startAsync() {
        scope.launch(native) { start() }
    }

    fun stopAsync() {
        scope.launch(native) { stopLocked() }
    }

    fun signOutAsync() {
        scope.launch(native) { signOut() }
    }

    fun reauthAsync() {
        scope.launch(native) { reauth() }
    }

    private fun stopLocked() {
        if (running) {
            TailnetNative.nativeStop()
            running = false
        }
        orbitPeer = null
        remotePlayMapped = false
        pinned.clear()
        _status.value = NodeStatus()
        _signedIn.value = stateFile().exists()
    }

    suspend fun signOut() = withContext(native) {
        stopLocked()
        stateDir.listFiles()?.forEach { f ->
            val p = f.toPath()
            if (Files.isSymbolicLink(p) || Files.isRegularFile(p, LinkOption.NOFOLLOW_LINKS)) Files.deleteIfExists(p)
        }
        _error.value = null
        _signedIn.value = stateFile().exists()
    }

    suspend fun reauth(): Int = withContext(native) {
        if (running) TailnetNative.nativeReauth() else TailnetCodes.E_STATE
    }

    fun pause() {
        scope.launch(native) { if (running) TailnetNative.nativePause() }
    }

    fun resume() {
        scope.launch(native) { if (running) TailnetNative.nativeResume() }
        refreshes.trySend(Unit)
    }

    suspend fun mapTcp(peerIp: String, port: Int): Int = withContext(native) {
        mapLocked(peerIp, port, 0, pin = false)
    }

    suspend fun lease(peerIp: String, port: Int, preferredLocal: Int = 0): Lease? = withContext(native) {
        val lp = mapLocked(peerIp, port, preferredLocal, pin = true)
        if (lp > 0) Lease(lp, _generation.value) else null
    }

    suspend fun release(lease: Lease) = withContext(native) {
        if (lease.generation == _generation.value) releaseLocked(lease.port)
    }

    private fun mapLocked(peerIp: String, port: Int, preferredLocal: Int, pin: Boolean): Int {
        val ip = Ipv4.parse(peerIp) ?: return TailnetCodes.E_STATE
        if (!running) return TailnetCodes.E_STATE
        var r = if (preferredLocal > 0) TailnetNative.nativeMap(TailnetCodes.PROTO_TCP, ip, port, preferredLocal) else 0
        if (r <= 0) r = TailnetNative.nativeMap(TailnetCodes.PROTO_TCP, ip, port, 0)
        if (r > 0 && pin) pinned[r] = (pinned[r] ?: 0) + 1
        return r
    }

    suspend fun unmapTcp(localPort: Int) = withContext(native) {
        if (running && localPort > 0 && localPort != ORBIT_PORT && localPort !in pinned) {
            TailnetNative.nativeUnmap(TailnetCodes.PROTO_TCP, localPort)
        }
    }

    private fun releaseLocked(localPort: Int) {
        val n = pinned[localPort] ?: return
        if (n > 1) {
            pinned[localPort] = n - 1
        } else {
            pinned.remove(localPort)
            if (running && localPort != ORBIT_PORT) TailnetNative.nativeUnmap(TailnetCodes.PROTO_TCP, localPort)
        }
    }

    suspend fun mapRemotePlay(peerIp: String): Boolean = withContext(native) {
        val ip = Ipv4.parse(peerIp) ?: return@withContext false
        if (!running) return@withContext false
        unmapRemotePlayLocked()
        val ok = RP_PORTS.all { (proto, port) -> TailnetNative.nativeMap(proto, ip, port, port) == port }
        if (ok) remotePlayMapped = true else RP_PORTS.forEach { (proto, port) -> TailnetNative.nativeUnmap(proto, port) }
        ok
    }

    suspend fun unmapRemotePlay() = withContext(native) { unmapRemotePlayLocked() }

    private fun unmapRemotePlayLocked() {
        if (!remotePlayMapped) return
        remotePlayMapped = false
        if (running) RP_PORTS.forEach { (proto, port) -> TailnetNative.nativeUnmap(proto, port) }
    }

    suspend fun mapOrbit(peerIp: String): Int = withContext(native) {
        val ip = Ipv4.parse(peerIp) ?: return@withContext TailnetCodes.E_STATE
        if (!running) return@withContext TailnetCodes.E_STATE
        val current = orbitPeer
        if (current != null && current != ip) {
            TailnetNative.nativeUnmap(TailnetCodes.PROTO_TCP, ORBIT_PORT)
            orbitPeer = null
        }
        val r = TailnetNative.nativeMap(TailnetCodes.PROTO_TCP, ip, ORBIT_PORT, ORBIT_PORT)
        if (r == ORBIT_PORT) orbitPeer = ip
        r
    }

    companion object {
        const val CONTROL_URL = "https://controlplane.tailscale.com"
        private val RP_PORTS = listOf(TailnetCodes.PROTO_TCP to 9295, TailnetCodes.PROTO_UDP to 9296, TailnetCodes.PROTO_UDP to 9302)
        private const val STATE_FILE = "tailnet-state.json"
        private const val POLL_MS = 5_000L
        private const val REFRESH_GAP_MS = 250L
    }
}
