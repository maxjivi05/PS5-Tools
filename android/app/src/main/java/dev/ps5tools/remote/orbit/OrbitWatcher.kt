package dev.ps5tools.remote.orbit

import dev.ps5tools.remote.data.ORBIT_PORT
import android.os.SystemClock
import dev.ps5tools.remote.data.Orbit
import dev.ps5tools.remote.data.OrbitResult
import dev.ps5tools.remote.data.RoutePlanner
import dev.ps5tools.remote.data.SavedConsole
import dev.ps5tools.remote.data.SettingsStore
import dev.ps5tools.remote.tailnet.Lease
import dev.ps5tools.remote.tailnet.NodeState
import dev.ps5tools.remote.tailnet.TailnetManager
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull

class OrbitWatcher(
    private val scope: CoroutineScope,
    private val store: SettingsStore,
    private val tailnet: TailnetManager,
    private val notifier: DownloadNotifier,
    private val visible: StateFlow<Boolean>,
) {
    private class Watch {
        var lease: Lease? = null
        var leasePeer: String? = null
        var tailnetFirst = false
        var failingSince = 0L
        var active = 0
    }

    private val wake = Channel<Unit>(Channel.CONFLATED)
    private val watched = HashMap<String, Watch>()
    private val _active = MutableStateFlow(0)
    val active: StateFlow<Int> = _active.asStateFlow()
    private val _activeConsole = MutableStateFlow<String?>(null)
    val activeConsole: StateFlow<String?> = _activeConsole.asStateFlow()

    fun poke() {
        wake.trySend(Unit)
    }

    fun start() {
        scope.launch { visible.collect { if (it) poke() } }
        scope.launch { loop() }
    }

    private suspend fun loop() {
        while (true) {
            if (!visible.value && _active.value == 0) {
                releaseAll()
                wake.receive()
                continue
            }
            pollAll()
            withTimeoutOrNull(if (_active.value > 0) ACTIVE_MS else IDLE_MS) { wake.receive() }
        }
    }

    private suspend fun pollAll() {
        val consoles = store.consoles.first().filter { Orbit.isToken(it.orbitToken) }
        val ids = consoles.mapTo(HashSet()) { it.id }
        watched.keys.filter { it !in ids }.forEach { id -> forget(id) }
        for (console in consoles) {
            val watch = watched.getOrPut(console.id) { Watch() }
            when (val result = fetch(console, watch)) {
                is OrbitResult.Jobs -> {
                    watch.failingSince = 0L
                    watch.active = notifier.show(console, result.jobs)
                }
                OrbitResult.Unauthorized -> {
                    store.updateConsoles { list ->
                        list.map { if (it.id == console.id && it.orbitToken == console.orbitToken) it.copy(orbitToken = null) else it }
                    }
                    forget(console.id)
                }
                OrbitResult.Unreachable -> {
                    val now = SystemClock.elapsedRealtime()
                    if (watch.failingSince == 0L) {
                        watch.failingSince = now
                    } else if (now - watch.failingSince > LOST_MS && watch.active > 0) {
                        notifier.clear(console.id)
                        watch.active = 0
                    }
                }
            }
        }
        _activeConsole.value = watched.filterValues { it.active > 0 }.keys.singleOrNull()
        _active.value = watched.values.sumOf { it.active }
    }

    private suspend fun fetch(console: SavedConsole, watch: Watch): OrbitResult {
        val token = console.orbitToken ?: return OrbitResult.Unauthorized
        val lan = console.lanIp
        val attempts = if (watch.tailnetFirst) listOf(true, false) else listOf(false, true)
        for (viaTailnet in attempts) {
            val result = if (viaTailnet) {
                overTailnet(console, watch, token)
            } else {
                lan?.let { Orbit.jobs(it, ORBIT_PORT, token, LAN_TIMEOUT_MS) }
            } ?: continue
            if (result == OrbitResult.Unreachable) continue
            watch.tailnetFirst = viaTailnet
            return result
        }
        return OrbitResult.Unreachable
    }

    private suspend fun overTailnet(console: SavedConsole, watch: Watch, token: String): OrbitResult? {
        val peer = console.tailnetIp
        if (peer == null || tailnet.status.value.state != NodeState.RUNNING) {
            dropLease(watch)
            return null
        }
        if (watch.leasePeer != peer) dropLease(watch)
        val lease = watch.lease ?: tailnet.lease(peer, ORBIT_PORT)?.also {
            watch.lease = it
            watch.leasePeer = peer
        } ?: return null
        val result = Orbit.jobs(RoutePlanner.LOOPBACK, lease.port, token, TAILNET_TIMEOUT_MS, hostHeader = RoutePlanner.LOOPBACK)
        if (result == OrbitResult.Unreachable) dropLease(watch)
        return result
    }

    private suspend fun dropLease(watch: Watch) {
        val lease = watch.lease ?: return
        watch.lease = null
        watch.leasePeer = null
        tailnet.release(lease)
    }

    private suspend fun forget(id: String) {
        val watch = watched.remove(id) ?: return
        dropLease(watch)
        notifier.clear(id)
    }

    private suspend fun releaseAll() {
        watched.values.forEach { dropLease(it) }
    }

    private companion object {
        const val ACTIVE_MS = 2_000L
        const val IDLE_MS = 15_000L
        const val LOST_MS = 120_000L
        const val LAN_TIMEOUT_MS = 2_000
        const val TAILNET_TIMEOUT_MS = 6_000
    }
}
