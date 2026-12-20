package dev.ps5tools.remote.ui

import androidx.annotation.StringRes
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import dev.ps5tools.remote.App
import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.ConsoleProbe
import dev.ps5tools.remote.data.DiscoverInfo
import dev.ps5tools.remote.data.DiscoverService
import dev.ps5tools.remote.data.ORBIT_SERVICE
import dev.ps5tools.remote.data.InstallResult
import dev.ps5tools.remote.data.InstallStep
import dev.ps5tools.remote.data.Installer
import dev.ps5tools.remote.data.Orbit
import dev.ps5tools.remote.data.PairResult
import dev.ps5tools.remote.data.PayloadBundle
import dev.ps5tools.remote.data.Power
import dev.ps5tools.remote.data.RemotePlay
import dev.ps5tools.remote.data.Route
import dev.ps5tools.remote.data.RouteKind
import dev.ps5tools.remote.data.RoutePlanner
import dev.ps5tools.remote.data.SavedConsole
import dev.ps5tools.remote.data.Versions
import dev.ps5tools.remote.tailnet.Lease
import dev.ps5tools.remote.tailnet.NodeState
import dev.ps5tools.remote.tailnet.ServiceTunnel
import dev.ps5tools.remote.tailnet.TailnetCodes
import dev.ps5tools.remote.tailnet.TailnetManager
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.async
import kotlinx.coroutines.delay
import kotlinx.coroutines.channels.BufferOverflow
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull

class ConsoleTab(val id: String, val name: String = "", val port: Int = 0, val path: String = "/", val direct: Boolean = true) {
    override fun equals(other: Any?): Boolean = other is ConsoleTab && other.id == id
    override fun hashCode(): Int = id.hashCode()

    companion object {
        val PS5TOOLS = ConsoleTab("ps5tools")
        val ORBIT = ConsoleTab(ORBIT_SERVICE)

        fun of(service: DiscoverService): ConsoleTab {
            val path = service.path.takeIf { it.startsWith("/") } ?: "/"
            return ConsoleTab(service.id, service.name, service.port, path, service.tailnet)
        }
    }
}

enum class Phase { RESOLVING, READY, UNREACHABLE }

enum class Fix { TURN_ON, SIGN_IN }

data class UpdateUi(val version: String, val step: InstallStep? = null)

data class Page(val url: String, val nonce: Int = 0)

data class ConsoleUi(
    val name: String = "",
    val phase: Phase = Phase.RESOLVING,
    val tab: ConsoleTab = ConsoleTab.PS5TOOLS,
    val services: List<ConsoleTab> = emptyList(),
    val route: Route? = null,
    val pages: Map<ConsoleTab, Page> = emptyMap(),
    val failed: Set<ConsoleTab> = emptySet(),
    @StringRes val message: Int? = null,
    val fix: Fix? = null,
    val update: UpdateUi? = null,
    val generation: Int = 0,
    val reconnecting: Boolean = false,
    val waking: Boolean = false,
) {
    val tabs: List<ConsoleTab>
        get() = listOf(ConsoleTab.PS5TOOLS) + services

}

data class Notice(@StringRes val text: Int, val arg: String? = null)

private enum class Wake { NETWORK, TAILNET, FAILURE }

class ConsoleViewModel(private val app: App, private val consoleId: String, startTab: ConsoleTab) : ViewModel() {
    private val store = app.store
    private val tailnet = app.tailnet
    private val _ui = MutableStateFlow(ConsoleUi(tab = startTab))
    private var orbitToken: String? = null
    val ui: StateFlow<ConsoleUi> = _ui.asStateFlow()
    private val _notices = MutableSharedFlow<Notice>(extraBufferCapacity = 4, onBufferOverflow = BufferOverflow.DROP_OLDEST)
    val notices: SharedFlow<Notice> = _notices.asSharedFlow()
    private val _logins = MutableSharedFlow<String>(extraBufferCapacity = 1, onBufferOverflow = BufferOverflow.DROP_OLDEST)
    val logins: SharedFlow<String> = _logins.asSharedFlow()
    private val _plays = MutableSharedFlow<String>(extraBufferCapacity = 1, onBufferOverflow = BufferOverflow.DROP_OLDEST)
    val plays: SharedFlow<String> = _plays.asSharedFlow()
    private val _link = MutableStateFlow<LinkState?>(null)
    val link: StateFlow<LinkState?> = _link.asStateFlow()
    private var pairing: Job? = null
    private val bundle = viewModelScope.async { PayloadBundle.load(app.assets) }
    private var job: Job? = null
    private var updating: Job? = null
    private var fixing: Job? = null
    private val routing = Mutex()
    private var consoleLease: Lease? = null
    private var wokeAt = 0L
    private val serviceLeases = mutableMapOf<Int, Lease>()
    private val tunnels = mutableMapOf<Pair<Int, Int>, ServiceTunnel>()
    private var peerIp: String? = null
    private var info: DiscoverInfo? = null
    private var known: SavedConsole? = null
    private var cleared = false
    private var pending: Wake? = null
    private val wakes = Channel<Unit>(Channel.CONFLATED)

    init {
        resolve()
        viewModelScope.launch { app.network.changes.collect { poke(Wake.NETWORK) } }
        viewModelScope.launch {
            tailnet.status.map { it.state == NodeState.RUNNING }.distinctUntilChanged().drop(1).collect { if (it) poke(Wake.TAILNET) }
        }
        supervise()
    }

    fun retry() {
        fixing?.cancel()
        val current = _ui.value
        if (current.phase != Phase.READY || current.route == null) {
            resolve()
            return
        }
        job?.cancel()
        job = viewModelScope.launch {
            routing.withLock {
                if (!resolveOnce(keep = true)) _ui.update { it.copy(reconnecting = true) }
            }
        }
    }

    fun dismissLink() {
        if (pairing?.isActive == true) return
        _link.value = null
    }

    fun remotePlay() {
        val route = _ui.value.route
        val found = info
        if (pairing?.isActive == true) return
        pairing = viewModelScope.launch {
            val console = store.console(consoleId) ?: return@launch
            if (route?.kind == RouteKind.TAILNET && found != null && console.rp != null) {
                if (found.remote?.remotePlay == true) _plays.tryEmit(consoleId)
                else _notices.tryEmit(Notice(R.string.pair_needs_update))
                return@launch
            }
            if (route?.kind != RouteKind.LAN || found == null) {
                _notices.tryEmit(Notice(R.string.lan_no_wifi))
                return@launch
            }
            if (console.rp != null) {
                _plays.tryEmit(consoleId)
                return@launch
            }
            val name = _ui.value.name.ifBlank { console.name }
            _link.value = LinkState(name, LinkStage.PAIRING)
            val started = System.currentTimeMillis()
            val result = RemotePlay.pair(route.host, found.httpPort)
            delay((ConsolesViewModel.STAGE_MIN_MS - (System.currentTimeMillis() - started)).coerceAtLeast(0))
            when (result) {
                is PairResult.Paired -> {
                    store.savePairing(consoleId, result.keys, route.host)
                    _link.value = LinkState(name, LinkStage.PAIRED)
                    delay(Motion.SUCCESS_HOLD_MS + ConsolesViewModel.LINK_HOLD_MS)
                    _link.value = null
                    _plays.tryEmit(consoleId)
                }
                is PairResult.Failed -> _link.value = LinkState(name, LinkStage.FAILED, ConsolesViewModel.pairMessage(result.reason))
            }
        }
    }

    fun onLoadFailed(tab: ConsoleTab) {
        _ui.update { if (tab in it.pages) it.copy(failed = it.failed + tab) else it }
        poke(Wake.FAILURE)
    }

    fun openLink(host: String?, port: Int): Boolean {
        val current = _ui.value
        if (current.phase != Phase.READY) return false
        val saved = known
        val hosts = setOfNotNull(current.route?.host, saved?.lanIp, saved?.tailnetIp, peerIp)
        val homePort = info?.port ?: saved?.httpPort ?: return false
        val tab = ConsoleState.tabForLink(host, port, current, hosts, homePort, TailnetManager.ORBIT_PORT) ?: return false
        if (tab == current.tab) return false
        selectTab(tab)
        return true
    }

    fun selectTab(tab: ConsoleTab) {
        val current = _ui.value
        if (current.phase == Phase.RESOLVING) {
            _ui.update { it.copy(tab = it.tabs.firstOrNull { t -> t == tab } ?: tab) }
            return
        }
        if (current.phase != Phase.READY) return
        val chosen = current.tabs.firstOrNull { it == tab } ?: return
        val route = current.route ?: return
        if (chosen == current.tab && current.pages[chosen] != null && chosen !in current.failed) return
        _ui.update { it.copy(tab = chosen, message = null, fix = null) }
        job?.cancel()
        job = viewModelScope.launch { routing.withLock { showTab(chosen, route) } }
    }

    fun fix() {
        when (_ui.value.fix) {
            Fix.TURN_ON -> {
                app.setRemoteAccess(true)
                resolve()
            }
            Fix.SIGN_IN -> {
                fixing?.cancel()
                fixing = viewModelScope.launch {
                    val s = tailnet.status.value
                    if (s.state == NodeState.NEEDS_LOGIN && s.loginUrl.isNotEmpty()) {
                        _logins.tryEmit(s.loginUrl)
                    } else {
                        if (s.state == NodeState.SIGNED_OUT) tailnet.reauth()
                        val url = withTimeoutOrNull(NODE_WAIT_MS) { tailnet.loginUrls.first() }
                        if (url != null) _logins.tryEmit(url)
                    }
                    withTimeoutOrNull(LOGIN_WAIT_MS) { tailnet.status.first { it.state == NodeState.RUNNING } }
                    if (_ui.value.phase != Phase.READY) resolve()
                }
            }
            null -> resolve()
        }
    }

    fun update() {
        val current = _ui.value
        val route = current.route ?: return
        val running = info ?: return
        if (updating?.isActive == true || current.update == null) return
        updating = viewModelScope.launch {
            val payload = bundle.await() ?: return@launch
            _ui.update { it.copy(update = it.update?.copy(step = InstallStep.COPYING)) }
            val result = Installer.install(route.host, payload, running.copy(httpPort = route.port), viaPldmgr = false) { step ->
                _ui.update { it.copy(update = it.update?.copy(step = step)) }
            }
            when (result) {
                is InstallResult.Done -> {
                    _notices.tryEmit(Notice(R.string.updated_to, result.info.version))
                    _ui.update { it.copy(generation = it.generation + 1) }
                    resolve()
                }
                is InstallResult.Failed -> {
                    _ui.update { it.copy(update = it.update?.copy(step = null)) }
                    _notices.tryEmit(Notice(result.message))
                }
            }
        }
    }

    private fun poke(reason: Wake) {
        val now = pending
        if (now == null || reason.ordinal < now.ordinal) pending = reason
        wakes.trySend(Unit)
    }

    private fun supervise() {
        viewModelScope.launch {
            var failures = 0
            var attempt = 0
            var lapsed = false
            while (true) {
                val s = _ui.value
                val troubled = s.phase != Phase.READY || s.reconnecting || lapsed
                withTimeoutOrNull(if (troubled) ConsoleState.backoffMs(attempt) else SERVICES_REFRESH_MS) { wakes.receive() }
                _ui.subscriptionCount.first { it > 0 }
                job?.join()
                val reason = pending
                pending = null
                if (updating?.isActive == true) continue
                val now = _ui.value
                when (now.phase) {
                    Phase.RESOLVING -> continue
                    Phase.UNREACHABLE -> {
                        wakeIfResting()
                        if (routing.withLock { resolveOnce(keep = false, quiet = true) }) {
                            attempt = 0
                            failures = 0
                            lapsed = false
                        } else {
                            attempt++
                        }
                    }
                    Phase.READY -> {
                        val route = now.route ?: continue
                        val stale = route.kind == RouteKind.TAILNET && consoleLease?.generation != tailnet.generation.value
                        val forced = stale || reason == Wake.NETWORK || reason == Wake.TAILNET
                        val found = if (forced) null else probe(route)
                        if (found != null) {
                            failures = 0
                            routing.withLock { applyDiscovery(found, route) }
                            attempt = 0
                            val recovered = lapsed
                            lapsed = false
                            _ui.update { if (recovered && it.failed.isNotEmpty()) ConsoleState.retarget(it, emptyMap()).copy(reconnecting = false) else it.copy(reconnecting = false) }
                        } else {
                            failures++
                            lapsed = true
                            if (wakeIfResting()) {
                                failures = ConsoleState.REROUTE_AFTER
                            }
                            if (ConsoleState.shouldReroute(failures, forced)) {
                                if (stale || reason == Wake.NETWORK || failures >= ConsoleState.REROUTE_AFTER) _ui.update { it.copy(reconnecting = true) }
                                if (routing.withLock { resolveOnce(keep = true) }) {
                                    failures = 0
                                    attempt = 0
                                    lapsed = false
                                } else {
                                    attempt++
                                    _ui.update { it.copy(reconnecting = true) }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    private suspend fun wakeIfResting(): Boolean {
        val console = store.console(consoleId) ?: return false
        val ip = console.lanIp ?: return false
        val keys = console.rp ?: return false
        val now = System.currentTimeMillis()
        if (now - wokeAt < WAKE_GAP_MS) return false
        if (RemotePlay.power(RemotePlay.probe(ip)) != Power.REST) return false
        wokeAt = now
        _ui.update { it.copy(waking = true) }
        try {
            val wakeUntil = System.currentTimeMillis() + ConsolesViewModel.WAKE_MS
            var awake = false
            while (!awake && System.currentTimeMillis() < wakeUntil) {
                RemotePlay.wake(ip, keys)
                awake = RemotePlay.awaitAwake(ip, ConsolesViewModel.WAKE_RETRY_MS)
            }
            if (!awake) return false
            val until = System.currentTimeMillis() + ConsolesViewModel.TOOLS_MS
            while (System.currentTimeMillis() < until) {
                if (ConsoleProbe.discover(ip, console.httpPort, LAN_TIMEOUT_MS) != null) return true
                delay(1_000)
            }
            return false
        } finally {
            _ui.update { it.copy(waking = false) }
        }
    }

    private suspend fun probe(route: Route): DiscoverInfo? =
        ConsoleProbe.discover(route.host, route.port, if (route.kind == RouteKind.LAN) LAN_TIMEOUT_MS else TAILNET_TIMEOUT_MS)

    private suspend fun applyDiscovery(found: DiscoverInfo, route: Route) {
        info = found
        val current = _ui.value
        if (current.route != route) return
        val services = tabsFor(found, route)
        if (ConsoleState.sameServices(services, current.services)) return
        val gone = ConsoleState.gonePorts(current.services, services)
        _ui.update { ConsoleState.withServices(it, services) }
        releasePorts(gone)
        val after = _ui.value
        if (after.phase == Phase.READY && after.pages[after.tab] == null && after.message == null) showTab(after.tab, route)
    }

    private suspend fun urlFor(tab: ConsoleTab, route: Route): Pair<String?, Int?> = when (tab) {
        ConsoleTab.PS5TOOLS -> route.baseUrl to null
        ConsoleTab.ORBIT -> {
            val r = if (route.kind == RouteKind.TAILNET) peerIp?.let { tailnet.mapOrbit(it) } ?: TailnetCodes.E_STATE else TailnetManager.ORBIT_PORT
            if (r == TailnetManager.ORBIT_PORT) {
                RoutePlanner.orbit(route).baseUrl to null
            } else {
                null to if (r == TailnetCodes.E_IO) R.string.error_orbit_port_busy else R.string.error_offline
            }
        }
        else -> {
            if (route.kind == RouteKind.LAN) {
                "http://${route.host}:${tab.port}${tab.path}" to null
            } else {
                val lp = withContext(NonCancellable) { if (tab.direct) pinService(tab.port) else tunnelTo(tab.port, route) }
                if (lp > 0) "http://${RoutePlanner.LOOPBACK}:$lp${tab.path}" to null else null to R.string.error_offline
            }
        }
    }

    private suspend fun showTab(tab: ConsoleTab, route: Route) {
        val (url, message) = urlFor(tab, route)
        _ui.update {
            val held = it.pages[tab]
            val pages = when {
                url == null -> it.pages - tab
                held == null -> it.pages + (tab to Page(url))
                tab in it.failed -> it.pages + (tab to Page(url, held.nonce + 1))
                held.url != url -> it.pages + (tab to Page(url, held.nonce))
                else -> it.pages
            }
            it.copy(tab = tab, phase = Phase.READY, pages = pages, failed = it.failed - tab, message = message, fix = null)
        }
    }

    private fun resolve() {
        job?.cancel()
        _ui.update { it.copy(phase = Phase.RESOLVING, message = null, fix = null, pages = emptyMap(), failed = emptySet(), reconnecting = false) }
        job = viewModelScope.launch { routing.withLock { resolveOnce(keep = false) } }
    }

    private suspend fun resolveOnce(keep: Boolean, quiet: Boolean = false): Boolean {
        if (quiet && _ui.value.phase == Phase.RESOLVING) return false
        val console = store.console(consoleId)
        if (console == null) {
            if (!keep) _ui.update { it.copy(phase = Phase.UNREACHABLE) }
            return false
        }
        known = console
        if (_ui.value.name.isBlank()) _ui.update { it.copy(name = console.name) }
        orbitToken = console.orbitToken
        val found = viaLan(console) ?: viaTailnet(console)
        val retain = keep && _ui.value.phase == Phase.READY && _ui.value.pages.isNotEmpty()
        if (found == null) {
            if (!retain) {
                val (message, fix) = whyUnreachable(console)
                _ui.update { it.copy(phase = Phase.UNREACHABLE, message = message, fix = fix) }
            }
            return false
        }
        val (route, discovered) = found
        info = discovered
        dropTunnelsOff(route)
        if (route.kind == RouteKind.LAN) releaseTailnet()
        val bundled = bundle.await()?.version
        val outdated = bundled != null && discovered.isPs5Tools && Versions.newer(bundled, discovered.version)
        val services = tabsFor(discovered, route)
        val before = _ui.value
        val gone = ConsoleState.gonePorts(before.services, services)
        _ui.update {
            ConsoleState.withServices(it, services).copy(
                name = discovered.name.ifBlank { console.name },
                route = route,
                reconnecting = false,
                update = if (outdated) it.update?.takeIf { u -> u.version == bundled } ?: UpdateUi(bundled.orEmpty()) else null,
            )
        }
        releasePorts(gone)
        if (retain) {
            val shown = _ui.value
            val urls = shown.pages.keys.associateWith { urlFor(it, route).first }
            _ui.update { ConsoleState.retarget(it, urls) }
            val after = _ui.value
            if (after.pages[after.tab] == null) showTab(after.tab, route)
        } else {
            val wanted = _ui.value.tab
            showTab(services.firstOrNull { it == wanted } ?: ConsoleTab.PS5TOOLS, route)
        }
        return true
    }

    private fun tabsFor(found: DiscoverInfo, route: Route): List<ConsoleTab> =
        found.webServices.filter { route.kind != RouteKind.TAILNET || it.tailnet || found.tunnel }.map(ConsoleTab::of)

    private suspend fun pinService(port: Int): Int {
        val ip = peerIp ?: return TailnetCodes.E_STATE
        val held = serviceLeases[port]
        val lease = pin(ip, port, held, reuse = true, preferred = held?.port ?: port) ?: return TailnetCodes.E_IO
        serviceLeases[port] = lease
        return lease.port
    }

    private suspend fun pin(ip: String, port: Int, held: Lease?, reuse: Boolean, preferred: Int): Lease? {
        if (reuse && held != null && held.generation == tailnet.generation.value) return held
        val lease = tailnet.lease(ip, port, preferred) ?: return null
        if (cleared) {
            tailnet.release(lease)
            return null
        }
        if (held != null) tailnet.release(held)
        return lease
    }

    private suspend fun tunnelTo(port: Int, route: Route): Int {
        val key = route.port to port
        tunnels[key]?.let { return it.localPort }
        val opened = withContext(Dispatchers.IO) { ServiceTunnel.open(route.port, port, route.baseUrl) } ?: return TailnetCodes.E_IO
        if (cleared) {
            opened.close()
            return TailnetCodes.E_STATE
        }
        tunnels[key] = opened
        return opened.localPort
    }

    private fun dropTunnelsOff(route: Route) {
        val stale = tunnels.keys.filter { route.kind != RouteKind.TAILNET || it.first != route.port }
        stale.forEach { tunnels.remove(it)?.close() }
    }

    private suspend fun releasePorts(ports: Set<Int>) {
        if (ports.isEmpty()) return
        tunnels.keys.filter { it.second in ports }.forEach { tunnels.remove(it)?.close() }
        val leases = ports.mapNotNull { serviceLeases.remove(it) }
        withContext(NonCancellable) { leases.forEach { tailnet.release(it) } }
    }

    private suspend fun releaseTailnet() {
        val leases = listOfNotNull(consoleLease) + serviceLeases.values
        consoleLease = null
        serviceLeases.clear()
        if (leases.isNotEmpty()) withContext(NonCancellable) { leases.forEach { tailnet.release(it) } }
    }

    private fun closeTunnels() {
        val open = tunnels.values.toList()
        tunnels.clear()
        open.forEach { it.close() }
    }

    private suspend fun whyUnreachable(console: SavedConsole): Pair<Int, Fix?> {
        if (!(app.remote.value ?: store.remoteAccess.first())) return R.string.away_remote_off to Fix.TURN_ON
        val status = tailnet.status.value
        return when {
            status.state == NodeState.NEEDS_LOGIN || status.state == NodeState.SIGNED_OUT -> R.string.away_signed_out to Fix.SIGN_IN
            status.state != NodeState.RUNNING -> R.string.error_network to null
            RoutePlanner.findPeer(console, status.peers) == null -> R.string.away_no_address to null
            RoutePlanner.findPeer(console, status.peers)?.online == false -> R.string.away_console_offline to null
            else -> R.string.error_offline to null
        }
    }

    fun onOrbitStorage(raw: String?) {
        val token = Orbit.tokenFromScript(raw) ?: return
        if (token == orbitToken) return
        orbitToken = token
        viewModelScope.launch {
            store.updateConsoles { list -> list.map { if (it.id == consoleId) it.copy(orbitToken = token) else it } }
            app.orbit.poke()
            app.askForNotifications()
        }
    }

    private suspend fun viaLan(console: SavedConsole): Pair<Route, DiscoverInfo>? {
        val ip = console.lanIp ?: return null
        val info = ConsoleProbe.discover(ip, console.httpPort, LAN_TIMEOUT_MS) ?: return null
        val route = RoutePlanner.choose(console, lanAnswers = true, tailnetRunning = false, peerOnline = null)
        if (route != RouteKind.LAN) return null
        store.saveLan(ip, info)
        return Route(RouteKind.LAN, ip, info.port) to info
    }

    private suspend fun viaTailnet(console: SavedConsole): Pair<Route, DiscoverInfo>? {
        if (app.remote.value ?: store.remoteAccess.first()) {
            withTimeoutOrNull(NODE_WAIT_MS) { tailnet.status.first { it.state == NodeState.RUNNING } }
        }
        val status = tailnet.status.value
        val peer = RoutePlanner.findPeer(console, status.peers)
        val ip = console.tailnetIp ?: peer?.ip ?: return null
        val kind = RoutePlanner.choose(console.copy(lanIp = null, tailnetIp = ip), false, status.state == NodeState.RUNNING, peer?.online)
        if (kind != RouteKind.TAILNET) return null
        val moved = peerIp != null && peerIp != ip
        if (moved) {
            closeTunnels()
            val old = serviceLeases.values.toList()
            serviceLeases.clear()
            withContext(NonCancellable) { old.forEach { tailnet.release(it) } }
        }
        val held = consoleLease
        val lease = withContext(NonCancellable) {
            pin(ip, console.httpPort, held, reuse = !moved, preferred = held?.port ?: console.localPort)
        } ?: return null
        consoleLease = lease
        peerIp = ip
        val lp = lease.port
        val info = ConsoleProbe.discover(RoutePlanner.LOOPBACK, lp, TAILNET_TIMEOUT_MS) ?: return null
        if (console.localPort != lp || console.tailnetIp != ip) {
            store.updateConsoles { list -> list.map { if (it.id == console.id) it.copy(localPort = lp, tailnetIp = ip) else it } }
        }
        return RoutePlanner.tailnet(lp) to info
    }

    override fun onCleared() {
        cleared = true
        closeTunnels()
        val leases = listOfNotNull(consoleLease) + serviceLeases.values
        consoleLease = null
        serviceLeases.clear()
        if (leases.isNotEmpty()) app.scope.launch { leases.forEach { tailnet.release(it) } }
        super.onCleared()
    }

    private companion object {
        const val LAN_TIMEOUT_MS = 2_500
        const val TAILNET_TIMEOUT_MS = 8_000
        const val NODE_WAIT_MS = 15_000L
        const val LOGIN_WAIT_MS = 5 * 60_000L
        const val SERVICES_REFRESH_MS = 20_000L
        const val WAKE_GAP_MS = 90_000L
    }
}
