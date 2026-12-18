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
import dev.ps5tools.remote.data.RemotePlay
import dev.ps5tools.remote.data.Route
import dev.ps5tools.remote.data.RouteKind
import dev.ps5tools.remote.data.RoutePlanner
import dev.ps5tools.remote.data.SavedConsole
import dev.ps5tools.remote.data.Versions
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
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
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

enum class Phase { RESOLVING, READY, UNREACHABLE, LOST }

enum class Fix { TURN_ON, SIGN_IN }

data class UpdateUi(val version: String, val step: InstallStep? = null)

data class ConsoleUi(
    val name: String = "",
    val phase: Phase = Phase.RESOLVING,
    val tab: ConsoleTab = ConsoleTab.PS5TOOLS,
    val services: List<ConsoleTab> = emptyList(),
    val route: Route? = null,
    val url: String? = null,
    val pages: Map<ConsoleTab, String> = emptyMap(),
    @StringRes val message: Int? = null,
    val fix: Fix? = null,
    val update: UpdateUi? = null,
    val generation: Int = 0,
) {
    val tabs: List<ConsoleTab>
        get() = listOf(ConsoleTab.PS5TOOLS) + services

    fun available(tab: ConsoleTab): Boolean = tab in tabs
}

data class Notice(@StringRes val text: Int, val arg: String? = null)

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
    private var pairing: Job? = null
    private val bundle = viewModelScope.async { PayloadBundle.load(app.assets) }
    private var job: Job? = null
    private var updating: Job? = null
    private var pinnedPort = 0
    private val servicePorts = mutableMapOf<Int, Int>()
    private val tunnels = mutableMapOf<Int, ServiceTunnel>()
    private var watching: Job? = null
    private var peerIp: String? = null
    private var info: DiscoverInfo? = null
    private var cleared = false

    init {
        resolve()
    }

    fun retry() = resolve()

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
            _notices.tryEmit(Notice(R.string.link_pairing))
            when (val result = RemotePlay.pair(route.host, found.httpPort)) {
                is PairResult.Paired -> {
                    store.savePairing(consoleId, result.keys, route.host)
                    _plays.tryEmit(consoleId)
                }
                is PairResult.Failed -> _notices.tryEmit(Notice(ConsolesViewModel.pairMessage(result.reason)))
            }
        }
    }

    fun onLoadFailed() {
        _ui.update { if (it.phase == Phase.READY) it.copy(phase = Phase.LOST) else it }
    }

    fun selectTab(tab: ConsoleTab) {
        val current = _ui.value
        if (current.phase != Phase.READY && current.phase != Phase.LOST) return
        if (!current.available(tab)) return
        val route = current.route ?: return
        job?.cancel()
        job = viewModelScope.launch { showTab(tab, route) }
    }

    fun fix() {
        when (_ui.value.fix) {
            Fix.TURN_ON -> {
                app.setRemoteAccess(true)
                resolve()
            }
            Fix.SIGN_IN -> viewModelScope.launch {
                val s = tailnet.status.value
                if (s.state == NodeState.NEEDS_LOGIN && s.loginUrl.isNotEmpty()) {
                    _logins.tryEmit(s.loginUrl)
                } else {
                    if (s.state == NodeState.SIGNED_OUT) tailnet.reauth()
                    val url = withTimeoutOrNull(NODE_WAIT_MS) { tailnet.loginUrls.first() }
                    if (url != null) _logins.tryEmit(url)
                }
                withTimeoutOrNull(LOGIN_WAIT_MS) { tailnet.status.first { it.state == NodeState.RUNNING } }
                resolve()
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

    private suspend fun showTab(tab: ConsoleTab, route: Route) {
        when (tab) {
            ConsoleTab.PS5TOOLS -> {
                _ui.update { it.copy(tab = tab, phase = Phase.READY, url = route.baseUrl, pages = it.pages + (tab to route.baseUrl), message = null, fix = null) }
            }
            ConsoleTab.ORBIT -> {
                if (route.kind == RouteKind.TAILNET) {
                    val ip = peerIp
                    val r = if (ip == null) TailnetCodes.E_STATE else tailnet.mapOrbit(ip)
                    if (r != TailnetManager.ORBIT_PORT) {
                        val msg = if (r == TailnetCodes.E_IO) R.string.error_orbit_port_busy else R.string.error_offline
                        _ui.update { it.copy(tab = tab, phase = Phase.READY, url = null, pages = it.pages - tab, message = msg, fix = null) }
                        return
                    }
                }
                val url = RoutePlanner.orbit(route).baseUrl
                _ui.update { it.copy(tab = tab, phase = Phase.READY, url = url, pages = it.pages + (tab to url), message = null, fix = null) }
            }
            else -> {
                val url = if (route.kind == RouteKind.LAN) {
                    "http://${route.host}:${tab.port}${tab.path}"
                } else {
                    val lp = withContext(NonCancellable) { if (tab.direct) pinService(tab.port) else tunnelTo(tab.port, route) }
                    if (lp > 0) "http://${RoutePlanner.LOOPBACK}:$lp${tab.path}" else null
                }
                _ui.update {
                    it.copy(
                        tab = tab,
                        phase = Phase.READY,
                        url = url,
                        pages = if (url == null) it.pages - tab else it.pages + (tab to url),
                        message = if (url == null) R.string.error_offline else null,
                        fix = null,
                    )
                }
            }
        }
    }

    private suspend fun pinService(port: Int): Int {
        val ip = peerIp ?: return TailnetCodes.E_STATE
        val held = servicePorts[port] ?: 0
        return pinPort(ip, port, if (held > 0) held else port, held) { servicePorts[port] = it }
    }

    private fun resolve() {
        job?.cancel()
        _ui.update { it.copy(phase = Phase.RESOLVING, message = null, fix = null, pages = emptyMap()) }
        job = viewModelScope.launch {
            val console = store.console(consoleId)
            if (console == null) {
                _ui.update { it.copy(phase = Phase.UNREACHABLE) }
                return@launch
            }
            _ui.update { it.copy(name = console.name) }
            orbitToken = console.orbitToken
            val found = viaLan(console) ?: viaTailnet(console)
            if (found == null) {
                val (message, fix) = whyUnreachable(console)
                _ui.update { it.copy(phase = Phase.UNREACHABLE, message = message, fix = fix) }
                return@launch
            }
            val (route, discovered) = found
            info = discovered
            val bundled = bundle.await()?.version
            val outdated = bundled != null && discovered.isPs5Tools && Versions.newer(bundled, discovered.version)
            val wanted = _ui.value.tab
            val services = tabsFor(discovered, route)
            val tab = services.firstOrNull { it == wanted } ?: ConsoleTab.PS5TOOLS
            _ui.update {
                it.copy(
                    name = discovered.name.ifBlank { console.name },
                    services = services,
                    route = route,
                    update = if (outdated) UpdateUi(bundled.orEmpty()) else null,
                )
            }
            showTab(tab, route)
            watch(route)
        }
    }

    private fun tabsFor(found: DiscoverInfo, route: Route): List<ConsoleTab> =
        found.webServices.filter { route.kind != RouteKind.TAILNET || it.tailnet || found.tunnel }.map(ConsoleTab::of)

    private fun watch(route: Route) {
        watching?.cancel()
        watching = viewModelScope.launch {
            while (true) {
                delay(SERVICES_REFRESH_MS)
                val current = _ui.value
                if (current.route != route || current.phase == Phase.RESOLVING) continue
                val found = ConsoleProbe.discover(route.host, route.port, if (route.kind == RouteKind.LAN) LAN_TIMEOUT_MS else TAILNET_TIMEOUT_MS)
                    ?: continue
                info = found
                val services = tabsFor(found, route)
                if (services.map { Triple(it.id, it.port, it.name) } != current.services.map { Triple(it.id, it.port, it.name) }) {
                    _ui.update { it.copy(services = services) }
                }
            }
        }
    }

    private suspend fun tunnelTo(port: Int, route: Route): Int {
        tunnels[port]?.let { return it.localPort }
        val opened = withContext(Dispatchers.IO) { ServiceTunnel.open(route.port, port, route.baseUrl) } ?: return TailnetCodes.E_IO
        if (cleared) {
            opened.close()
            return TailnetCodes.E_STATE
        }
        tunnels[port] = opened
        return opened.localPort
    }

    private fun closeTunnels() {
        val open = tunnels.values.toList()
        tunnels.clear()
        open.forEach { it.close() }
    }

    private suspend fun whyUnreachable(console: SavedConsole): Pair<Int, Fix?> {
        if (app.remote.value != true && !store.remoteAccess.first()) return R.string.away_remote_off to Fix.TURN_ON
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
        if (store.remoteAccess.first()) {
            withTimeoutOrNull(NODE_WAIT_MS) { tailnet.status.first { it.state == NodeState.RUNNING } }
        }
        val status = tailnet.status.value
        val peer = RoutePlanner.findPeer(console, status.peers)
        val ip = console.tailnetIp ?: peer?.ip ?: return null
        val kind = RoutePlanner.choose(console.copy(lanIp = null, tailnetIp = ip), false, status.state == NodeState.RUNNING, peer?.online)
        if (kind != RouteKind.TAILNET) return null
        if (peerIp != null && peerIp != ip) closeTunnels()
        if (peerIp != null && peerIp != ip && servicePorts.isNotEmpty()) {
            val old = servicePorts.values.toList()
            servicePorts.clear()
            withContext(NonCancellable) { old.forEach { tailnet.release(it) } }
        }
        val lp = withContext(NonCancellable) { pinPort(ip, console.httpPort, console.localPort, pinnedPort) { pinnedPort = it } }
        if (lp <= 0) return null
        peerIp = ip
        val info = ConsoleProbe.discover(RoutePlanner.LOOPBACK, lp, TAILNET_TIMEOUT_MS) ?: return null
        if (console.localPort != lp || console.tailnetIp != ip) {
            store.updateConsoles { list -> list.map { if (it.id == console.id) it.copy(localPort = lp, tailnetIp = ip) else it } }
        }
        return RoutePlanner.tailnet(lp) to info
    }

    private suspend fun pinPort(ip: String, port: Int, preferred: Int, held: Int, keep: (Int) -> Unit): Int {
        val lp = tailnet.mapTcp(ip, port, preferred, pin = true)
        if (lp <= 0) return lp
        if (cleared) {
            tailnet.release(lp)
            return lp
        }
        if (held != lp) {
            keep(lp)
            if (held > 0) tailnet.release(held)
        } else {
            tailnet.release(lp)
        }
        return lp
    }

    override fun onCleared() {
        cleared = true
        watching?.cancel()
        closeTunnels()
        val ports = (listOf(pinnedPort) + servicePorts.values).filter { it > 0 }
        pinnedPort = 0
        servicePorts.clear()
        if (ports.isNotEmpty()) app.scope.launch { ports.forEach { tailnet.release(it) } }
        super.onCleared()
    }

    private companion object {
        const val LAN_TIMEOUT_MS = 2_500
        const val TAILNET_TIMEOUT_MS = 8_000
        const val NODE_WAIT_MS = 15_000L
        const val LOGIN_WAIT_MS = 5 * 60_000L
        const val SERVICES_REFRESH_MS = 20_000L
    }
}
