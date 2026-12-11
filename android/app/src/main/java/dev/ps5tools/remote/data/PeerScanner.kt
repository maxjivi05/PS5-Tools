package dev.ps5tools.remote.data

import dev.ps5tools.remote.tailnet.NodeState
import dev.ps5tools.remote.tailnet.Peer
import dev.ps5tools.remote.tailnet.TailnetManager
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.sync.withPermit

class PeerScanner(
    private val scope: CoroutineScope,
    private val tailnet: TailnetManager,
    private val store: SettingsStore,
) {
    private val lock = Mutex()
    private val inFlight = HashSet<String>()
    private val gate = Semaphore(MAX_PARALLEL)

    fun start() {
        scope.launch {
            combine(tailnet.status, store.peerProbes) { status, probes -> status to probes }.collect { (status, probes) ->
                if (status.state == NodeState.RUNNING) scan(status.peers, probes)
            }
        }
    }

    private suspend fun scan(peers: List<Peer>, probes: List<PeerProbe>) {
        val now = System.currentTimeMillis()
        val known = probes.associateBy { it.ip }
        for (peer in peers) {
            if (!peer.online) continue
            val previous = known[peer.ip]
            if (previous != null && now - previous.checkedAt in 0 until TTL_MS) continue
            val claimed = lock.withLock { inFlight.add(peer.ip) }
            if (!claimed) continue
            scope.launch {
                try {
                    gate.withPermit { probe(peer) }
                } finally {
                    lock.withLock { inFlight.remove(peer.ip) }
                }
            }
        }
    }

    private suspend fun probe(peer: Peer) {
        val localPort = tailnet.mapTcp(peer.ip, DEFAULT_HTTP_PORT)
        if (localPort <= 0) return
        val info = try {
            ConsoleProbe.discover(RoutePlanner.LOOPBACK, localPort, PROBE_TIMEOUT_MS)
        } finally {
            tailnet.unmapTcp(localPort)
        }
        store.putProbe(
            PeerProbe(
                ip = peer.ip,
                isConsole = info != null,
                name = info?.name?.ifBlank { peer.name } ?: peer.name,
                httpPort = info?.port ?: DEFAULT_HTTP_PORT,
                checkedAt = System.currentTimeMillis(),
            ),
        )
    }

    private companion object {
        const val MAX_PARALLEL = 4
        const val TTL_MS = 10 * 60 * 1000L
        const val PROBE_TIMEOUT_MS = 6_000
    }
}
