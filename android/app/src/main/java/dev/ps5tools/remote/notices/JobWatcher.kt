package dev.ps5tools.remote.notices

import android.os.SystemClock
import android.webkit.CookieManager
import dev.ps5tools.remote.data.ActiveJobs
import dev.ps5tools.remote.data.ConsoleJobs
import dev.ps5tools.remote.data.JobsResult
import dev.ps5tools.remote.data.LiveJob
import dev.ps5tools.remote.data.NoticeKind
import dev.ps5tools.remote.data.ORBIT_PORT
import dev.ps5tools.remote.data.Orbit
import dev.ps5tools.remote.data.Route
import dev.ps5tools.remote.data.RouteKind
import dev.ps5tools.remote.data.RoutePlanner
import dev.ps5tools.remote.data.SavedConsole
import dev.ps5tools.remote.data.SettingsStore
import dev.ps5tools.remote.tailnet.Lease
import dev.ps5tools.remote.tailnet.NodeState
import dev.ps5tools.remote.tailnet.TailnetManager
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull

class JobWatcher(
    private val scope: CoroutineScope,
    private val store: SettingsStore,
    private val tailnet: TailnetManager,
    private val notices: Notices,
    private val visible: StateFlow<Boolean>,
) {
    private class Link(val port: Int) {
        var localPort = 0
        var lease: Lease? = null
        var leasePeer: String? = null
        var tailnetFirst = false
        var failingSince = 0L
        var triedAt = 0L
        var locked = false
        var jobs = emptyList<LiveJob>()
        val busy: Boolean get() = jobs.any { it.phase.keepsAlive }
    }

    private class Watch(console: SavedConsole) {
        val orbit = Link(ORBIT_PORT)
        var tools = Link(console.httpPort)
        var active = emptyList<LiveJob>()
        var settling = false
        val links: List<Link> get() = listOf(orbit, tools)
    }

    private val wake = Channel<Unit>(Channel.CONFLATED)
    private val watched = HashMap<String, Watch>()
    private val _active = MutableStateFlow(ActiveJobs())
    val active: StateFlow<ActiveJobs> = _active.asStateFlow()

    fun poke() {
        wake.trySend(Unit)
    }

    fun start() {
        scope.launch { visible.collect { if (it) poke() } }
        scope.launch {
            store.noticesOff.collect {
                notices.setOff(it)
                poke()
            }
        }
        scope.launch { loop() }
    }

    private suspend fun loop() {
        var woken = true
        while (true) {
            if (!visible.value && _active.value.total == 0) {
                watched.values.forEach { watch -> watch.links.forEach { dropLease(it) } }
                wake.receive()
                woken = true
                continue
            }
            pollAll(woken)
            val busy = _active.value.total > 0 || watched.values.any { it.settling }
            woken = withTimeoutOrNull(if (busy) ACTIVE_MS else IDLE_MS) { wake.receive() } != null
        }
    }

    private suspend fun pollAll(woken: Boolean) {
        val off = notices.off
        val consoles = store.consoles.first()
        val ids = consoles.mapTo(HashSet()) { it.id }
        watched.keys.filter { it !in ids }.forEach { id ->
            watched.remove(id)?.links?.forEach { dropLease(it) }
            notices.clear(id)
        }
        coroutineScope {
            for (console in consoles) {
                val watch = watched.getOrPut(console.id) { Watch(console) }
                if (watch.tools.port != console.httpPort) {
                    dropLease(watch.tools)
                    watch.tools = Link(console.httpPort)
                }
                watch.tools.localPort = console.localPort
                val token = console.orbitToken?.takeIf { Orbit.isToken(it) && NoticeKind.DOWNLOADS !in off }
                launch { poll(watch.orbit, token != null, woken) { orbitJobs(console, watch.orbit, token.orEmpty()) } }
                launch { poll(watch.tools, !off.containsAll(CONSOLE_KINDS), woken) { consoleJobs(console, watch.tools) } }
            }
        }
        for (console in consoles) {
            val watch = watched.getValue(console.id)
            val update = notices.show(console, watch.orbit.jobs + watch.tools.jobs)
            watch.active = update.active
            watch.settling = update.settling
        }
        _active.value = ActiveJobs.of(watched.mapValues { it.value.active })
    }

    private suspend fun poll(link: Link, wanted: Boolean, woken: Boolean, ask: suspend () -> JobsResult) {
        if (!wanted) {
            dropLease(link)
            link.jobs = emptyList()
            link.failingSince = 0L
            return
        }
        val now = SystemClock.elapsedRealtime()
        if (!woken && link.failingSince != 0L && !link.busy && now - link.triedAt < IDLE_MS) return
        link.triedAt = now
        when (val result = ask()) {
            is JobsResult.Jobs -> {
                link.failingSince = 0L
                link.jobs = result.jobs
            }
            JobsResult.Unauthorized -> {
                link.failingSince = 0L
                link.jobs = emptyList()
            }
            JobsResult.Unreachable -> {
                if (link.failingSince == 0L) link.failingSince = now
                val lost = link.busy && now - link.failingSince > LOST_MS
                link.jobs = if (lost) emptyList() else link.jobs.map { it.copy(rate = 0) }
            }
        }
    }

    private suspend fun orbitJobs(console: SavedConsole, link: Link, token: String): JobsResult {
        val result = reach(console, link) { route, timeoutMs ->
            Orbit.jobs(route.host, route.port, token, timeoutMs, hostHeader = RoutePlanner.LOOPBACK.takeIf { route.kind == RouteKind.TAILNET })
        }
        if (result == JobsResult.Unauthorized) {
            store.updateConsoles { list ->
                list.map { if (it.id == console.id && it.orbitToken == console.orbitToken) it.copy(orbitToken = null) else it }
            }
            dropLease(link)
        }
        return result
    }

    private suspend fun consoleJobs(console: SavedConsole, link: Link): JobsResult = reach(console, link) { route, timeoutMs ->
        val first = ConsoleJobs.jobs(route.host, route.port, timeoutMs, if (link.locked) cookie(route) else null)
        if (first != JobsResult.Unauthorized || link.locked) {
            first
        } else {
            link.locked = true
            cookie(route)?.let { ConsoleJobs.jobs(route.host, route.port, timeoutMs, it) } ?: first
        }
    }

    private fun cookie(route: Route): String? = runCatching { CookieManager.getInstance().getCookie(route.baseUrl) }.getOrNull()

    private suspend fun reach(console: SavedConsole, link: Link, ask: suspend (Route, Int) -> JobsResult): JobsResult {
        val attempts = if (link.tailnetFirst) listOf(true, false) else listOf(false, true)
        for (viaTailnet in attempts) {
            val result = if (viaTailnet) {
                overTailnet(console, link, ask)
            } else {
                console.lanIp?.let { ask(Route(RouteKind.LAN, it, link.port), LAN_TIMEOUT_MS) }
            } ?: continue
            if (result == JobsResult.Unreachable) continue
            link.tailnetFirst = viaTailnet
            return result
        }
        return JobsResult.Unreachable
    }

    private suspend fun overTailnet(console: SavedConsole, link: Link, ask: suspend (Route, Int) -> JobsResult): JobsResult? {
        val peer = console.tailnetIp
        if (peer == null || tailnet.status.value.state != NodeState.RUNNING) {
            dropLease(link)
            return null
        }
        if (link.leasePeer != peer) dropLease(link)
        val lease = link.lease ?: tailnet.lease(peer, link.port, link.localPort)?.also {
            link.lease = it
            link.leasePeer = peer
        } ?: return null
        val result = ask(RoutePlanner.tailnet(lease.port), TAILNET_TIMEOUT_MS)
        if (result == JobsResult.Unreachable) dropLease(link)
        return result
    }

    private suspend fun dropLease(link: Link) {
        val lease = link.lease ?: return
        link.lease = null
        link.leasePeer = null
        tailnet.release(lease)
    }

    private companion object {
        val CONSOLE_KINDS = NoticeKind.entries - NoticeKind.REMOTE_PLAY
        const val ACTIVE_MS = 2_000L
        const val IDLE_MS = 15_000L
        const val LOST_MS = 120_000L
        const val LAN_TIMEOUT_MS = 2_000
        const val TAILNET_TIMEOUT_MS = 6_000
    }
}
