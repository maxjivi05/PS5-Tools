package dev.ps5tools.remote.ui

import androidx.annotation.StringRes
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import dev.ps5tools.remote.App
import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.Addresses
import dev.ps5tools.remote.data.ConsoleProbe
import dev.ps5tools.remote.data.DdpReply
import dev.ps5tools.remote.data.Jailbreak
import dev.ps5tools.remote.data.JailbreakFailure
import dev.ps5tools.remote.data.JailbreakResult
import dev.ps5tools.remote.data.JailbreakRun
import dev.ps5tools.remote.data.JailbreakStage
import dev.ps5tools.remote.data.Loader
import dev.ps5tools.remote.data.reachable
import dev.ps5tools.remote.play.ConsolePilot
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import dev.ps5tools.remote.data.InstallResult
import dev.ps5tools.remote.data.InstallStep
import dev.ps5tools.remote.data.Installer
import dev.ps5tools.remote.data.LanConsole
import dev.ps5tools.remote.data.LanScanner
import dev.ps5tools.remote.data.LanState
import dev.ps5tools.remote.data.PayloadBundle
import dev.ps5tools.remote.data.Subnet
import java.util.concurrent.ConcurrentHashMap
import dev.ps5tools.remote.data.PairFailure
import dev.ps5tools.remote.data.PairResult
import dev.ps5tools.remote.data.PeerProbe
import dev.ps5tools.remote.data.Power
import dev.ps5tools.remote.data.RemotePlay
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.coroutineScope
import dev.ps5tools.remote.data.SavedConsole
import dev.ps5tools.remote.tailnet.NodeState
import dev.ps5tools.remote.tailnet.NodeStatus
import kotlinx.coroutines.Job
import kotlinx.coroutines.async
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.receiveAsFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.launch

sealed interface AddState {
    data object Idle : AddState
    data object Busy : AddState
    data class Failed(@StringRes val message: Int) : AddState
    data class Added(val id: String) : AddState
}

data class NetworkRow(
    val console: LanConsole,
    val step: InstallStep? = null,
    @StringRes val error: Int? = null,
    val autoloadMissed: Boolean = false,
    val tileMissed: Boolean = false,
    val done: Boolean = false,
    val failedAt: InstallStep? = null,
) {
    val busy: Boolean get() = step != null

    @get:StringRes
    val note: Int?
        get() = when {
            autoloadMissed && tileMissed -> R.string.install_both_missed
            autoloadMissed -> R.string.install_autoload_missed
            tileMissed -> R.string.install_tile_missed
            else -> null
        }

    val phase: InstallPhase
        get() = when {
            done -> InstallPhase.DONE
            error != null && step == null -> InstallPhase.FAILED
            else -> InstallPhase.RUNNING
        }
}

enum class LinkStage { PAIRING, PAIRED, WAKING, CONNECTING, CONNECTED, FAILED, NOTE, CONFIRM, RESTING, FINDING, STARTING, JAILBREAKING }

data class LinkState(val name: String, val stage: LinkStage, @StringRes val message: Int? = null, val cancellable: Boolean = false)

data class NetworkScan(val scanning: Boolean = false, val scanned: Boolean = false, val noWifi: Boolean = false)

class ConsolesViewModel(private val app: App) : ViewModel() {
    private val store = app.store
    private val tailnet = app.tailnet

    val consoles: StateFlow<List<SavedConsole>> = store.consoles.stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), emptyList())
    val remoteAccess: StateFlow<Boolean?> = app.remote
    val probes: StateFlow<List<PeerProbe>> = store.peerProbes.stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), emptyList())
    val status: StateFlow<NodeStatus> = tailnet.status
    val error: StateFlow<Int?> = tailnet.error
    val signedIn: StateFlow<Boolean> = tailnet.signedIn
    val loginUrls: SharedFlow<String> = tailnet.loginUrls

    private val _add = MutableStateFlow<AddState>(AddState.Idle)
    val add: StateFlow<AddState> = _add.asStateFlow()
    private var addJob: Job? = null
    private var wantLogin = false

    private val scanner = LanScanner(app)
    private val bundle = viewModelScope.async { PayloadBundle.load(app.assets) }
    private val _rows = MutableStateFlow<Map<String, NetworkRow>>(emptyMap())
    val rows: StateFlow<List<NetworkRow>> = _rows.map { m -> m.values.sortedWith(ROW_ORDER) }
        .stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), emptyList())
    private val _scan = MutableStateFlow(NetworkScan())
    val scan: StateFlow<NetworkScan> = _scan.asStateFlow()
    private val _bundled = MutableStateFlow<String?>(null)
    val bundled: StateFlow<String?> = _bundled.asStateFlow()
    private val openRequests = Channel<String>(Channel.BUFFERED)
    val opens: Flow<String> = openRequests.receiveAsFlow()
    private var scanJob: Job? = null
    private var scannedAt = 0L
    private var quietUntil = 0L
    val risen = RiseMemory()

    suspend fun live() {
        coroutineScope {
            launch { app.network.changes.collect { scan() } }
            while (true) {
                refreshKnown()
                delay(LIVE_MS)
            }
        }
    }

    private suspend fun refreshKnown() {
        if (scanJob?.isActive == true || linkJob?.isActive == true) return
        if (_rows.value.values.any { it.busy } || System.currentTimeMillis() < quietUntil) return
        if (_bundled.value == null) _bundled.value = bundle.await()?.version
        checkRest(everyone = true)
    }

    fun scanIfStale() {
        if (System.currentTimeMillis() - scannedAt > STALE_MS) scan()
    }

    fun scan() {
        if (scanJob?.isActive == true) return
        if (_rows.value.values.any { it.busy } || System.currentTimeMillis() < quietUntil) return
        scannedAt = System.currentTimeMillis()
        scanJob = viewModelScope.launch {
            val link = scanner.localLink()
            if (link == null) {
                _scan.value = NetworkScan(scanned = true, noWifi = true)
                scannedAt = 0L
                return@launch
            }
            _scan.value = NetworkScan(scanning = true)
            val version = bundle.await()?.version
            _bundled.value = version
            _rows.update { m -> m.mapValues { (_, row) -> if (row.busy) row else row.copy(error = null, autoloadMissed = false, tileMissed = false, done = false, failedAt = null) } }
            val seen = ConcurrentHashMap.newKeySet<String>()
            val probed = ConcurrentHashMap.newKeySet<String>()
            scanner.scan(link, version) { found ->
                seen += found.ip
                if (found.state != null) probed += found.ip
                put(found)
            }
            _rows.update { m ->
                m.filterValues { it.busy || it.console.ip in seen }.mapValues { (ip, row) ->
                    if (row.busy || ip in probed) row else row.copy(console = LanConsole(ip, name = row.console.name, ddp = row.console.ddp))
                }
            }
            checkRest()
            _scan.value = NetworkScan(scanned = true)
            scannedAt = System.currentTimeMillis()
        }
    }

    private val _resting = MutableStateFlow<Set<String>>(emptySet())
    val resting: StateFlow<Set<String>> = _resting.asStateFlow()
    private val _link = MutableStateFlow<LinkState?>(null)
    val link: StateFlow<LinkState?> = _link.asStateFlow()
    private var linkJob: Job? = null

    private suspend fun checkRest(everyone: Boolean = false) {
        val running = _rows.value.values.mapNotNull { r -> r.console.ip.takeIf { r.console.info != null } }.toSet()
        val candidates = consoles.value.filter { it.lanIp != null && (everyone || it.lanIp !in running) }
        val version = _bundled.value
        val gone = ConcurrentHashMap.newKeySet<String>()
        val answers = ConcurrentHashMap<String, LanConsole>()
        val rest = coroutineScope {
            candidates.map { c ->
                async {
                    val ip = c.lanIp!!
                    val info = ConsoleProbe.discover(ip, c.httpPort, SAVED_PROBE_MS)
                    if (info != null) {
                        LanConsole.probed(ip, false, info, version)?.let(::put)
                        null
                    } else {
                        gone += ip
                        val reply = RemotePlay.probe(ip)
                        reply?.let { answers[ip] = seen(ip, it) }
                        c.id.takeIf { RemotePlay.power(reply) == Power.REST }
                    }
                }
            }.awaitAll()
        }.filterNotNull().toSet()
        if (everyone && gone.isNotEmpty()) {
            _rows.update { m -> m.filter { (ip, row) -> ip !in gone || row.busy || (row.console.info == null && (answers.containsKey(ip) || row.console.jailbroken)) } }
        }
        answers.values.forEach(::put)
        _resting.value = rest
    }

    private suspend fun seen(ip: String, reply: DdpReply): LanConsole {
        val known = _rows.value[ip]?.console?.takeIf { it.info == null }
        val state = when {
            reply.standby -> LanState.NO_LOADER
            known?.jailbroken == true -> null
            withContext(Dispatchers.IO) { reachable(ip, Loader.PORT) } -> LanState.LOADER
            else -> LanState.NO_LOADER
        }
        return LanConsole(ip, name = reply.name, state = state, ddp = reply)
    }

    fun dismissLink() {
        val state = _link.value
        if (linkJob?.isActive == true && state?.cancellable != true) return
        if (state?.cancellable == true) linkJob?.cancel()
        _link.value = null
    }

    private var restAnswer: CompletableDeferred<Unit>? = null

    fun confirmLink() {
        restAnswer?.complete(Unit)
    }

    fun jailbreak(entry: HomeEntry) {
        val console = entry.saved
        val ip = entry.row?.console?.ip ?: return
        val keys = console?.rp
        val before = linkJob
        if (before?.isActive == true || entry.jailbreak == Jailbreak.NONE) return
        if (entry.jailbreak != Jailbreak.READY || keys == null) {
            val message = if (entry.jailbreak == Jailbreak.MANUAL) R.string.jailbreak_manual else R.string.jailbreak_first_time
            _link.value = LinkState(entry.name, LinkStage.NOTE, message)
            return
        }
        val show = { stage: LinkStage, message: Int? -> _link.value = LinkState(entry.name, stage, message, cancellable = true) }
        show(LinkStage.CONNECTING, null)
        linkJob = viewModelScope.launch {
            before?.join()
            val payload = bundle.await()
            if (payload == null) {
                _link.value = LinkState(entry.name, LinkStage.FAILED, R.string.install_error_bundle)
                return@launch
            }
            val pilot = ConsolePilot(ip, console.httpPort, keys, payload.icon) {
                val answer = CompletableDeferred<Unit>()
                restAnswer = answer
                show(LinkStage.CONFIRM, R.string.jailbreak_rest_warning)
                answer.await()
            }
            when (val result = JailbreakRun(pilot) { show(jailbreakStage(it), null) }.run()) {
                is JailbreakResult.Failed -> _link.value = LinkState(entry.name, LinkStage.FAILED, jailbreakMessage(result.reason))
                JailbreakResult.LoaderUp -> finishJailbreak(entry, LanConsole(ip, state = LanState.LOADER, loader = true))
                JailbreakResult.ToolsUp -> {
                    val info = ConsoleProbe.discover(ip, console.httpPort)
                    finishJailbreak(entry, LanConsole.probed(ip, info == null, info, payload.version) ?: return@launch)
                }
            }
        }
    }

    private suspend fun finishJailbreak(entry: HomeEntry, console: LanConsole) {
        put(console)
        _resting.update { it - entry.saved?.id.orEmpty() }
        _link.value = LinkState(entry.name, LinkStage.CONNECTED)
        delay(LINK_HOLD_MS * 2)
        _link.value = null
        if (console.shownState == LanState.RUNNING) openLan(console.ip) else install(console.ip)
    }

    fun pair(entry: HomeEntry) {
        val row = entry.row ?: return
        val info = row.console.info ?: return
        if (linkJob?.isActive == true) return
        val ip = row.console.ip
        linkJob = viewModelScope.launch {
            _link.value = LinkState(entry.name, LinkStage.PAIRING)
            val started = System.currentTimeMillis()
            val id = entry.saved?.id ?: store.saveLan(ip, info)
            val result = RemotePlay.pair(ip, info.httpPort)
            delay((STAGE_MIN_MS - (System.currentTimeMillis() - started)).coerceAtLeast(0))
            when (result) {
                is PairResult.Paired -> {
                    store.savePairing(id, result.keys, ip)
                    _link.value = LinkState(entry.name, LinkStage.PAIRED)
                    delay(Motion.SUCCESS_HOLD_MS + LINK_HOLD_MS)
                    _link.value = null
                }
                is PairResult.Failed -> _link.value = LinkState(entry.name, LinkStage.FAILED, pairMessage(result.reason))
            }
        }
    }

    fun rest(console: SavedConsole) {
        val ip = console.lanIp ?: return
        if (linkJob?.isActive == true) return
        linkJob = viewModelScope.launch {
            if (!RemotePlay.rest(ip, console.httpPort)) {
                _link.value = LinkState(console.name, LinkStage.FAILED, R.string.rest_busy)
                return@launch
            }
            _rows.update { it - ip }
            _resting.update { it + console.id }
        }
    }

    fun wake(console: SavedConsole) {
        val ip = console.lanIp ?: return
        val keys = console.rp ?: return
        if (linkJob?.isActive == true) return
        linkJob = viewModelScope.launch {
            _link.value = LinkState(console.name, LinkStage.WAKING)
            val start = System.currentTimeMillis()
            var awake = false
            while (!awake && System.currentTimeMillis() - start < WAKE_MS) {
                RemotePlay.wake(ip, keys)
                awake = RemotePlay.awaitAwake(ip, WAKE_RETRY_MS)
            }
            if (!awake) {
                _link.value = LinkState(console.name, LinkStage.FAILED, R.string.wake_timeout)
                return@launch
            }
            _resting.update { it - console.id }
            _link.value = LinkState(console.name, LinkStage.CONNECTING)
            val connecting = System.currentTimeMillis()
            var info: dev.ps5tools.remote.data.DiscoverInfo? = null
            val until = System.currentTimeMillis() + TOOLS_MS
            while (info == null && System.currentTimeMillis() < until) {
                info = ConsoleProbe.discover(ip, console.httpPort, 2_000)
                if (info == null) delay(1_000)
            }
            if (info == null) {
                _link.value = LinkState(console.name, LinkStage.FAILED, R.string.wake_no_tools)
                return@launch
            }
            put(LanConsole.probed(ip, false, info, _bundled.value) ?: LanConsole(ip, info = info, state = LanState.RUNNING))
            delay((STAGE_MIN_MS - (System.currentTimeMillis() - connecting)).coerceAtLeast(0))
            _link.value = LinkState(console.name, LinkStage.CONNECTED)
            delay(LINK_HOLD_MS)
            openRequests.trySend(console.id)
            delay(LINK_HOLD_MS)
            _link.value = null
        }
    }

    private fun put(found: LanConsole) {
        _rows.update { m ->
            val old = m[found.ip]
            val console = when {
                old == null -> found
                found.state != null && !old.busy -> found.copy(name = found.name ?: old.console.name, ddp = found.ddp ?: old.console.ddp)
                else -> old.console.merge(found)
            }
            m + (found.ip to (old?.copy(console = console) ?: NetworkRow(found)))
        }
    }

    private fun edit(ip: String, f: (NetworkRow) -> NetworkRow) {
        _rows.update { m -> m[ip]?.let { m + (ip to f(it)) } ?: m }
    }

    val onboarded: StateFlow<Boolean?> = store.onboarded.stateIn(viewModelScope, SharingStarted.Eagerly, null)

    fun finishSetup() {
        _rows.update { m -> m.mapValues { (_, row) -> if (row.done) row.copy(done = false) else row } }
        viewModelScope.launch { store.setOnboarded() }
    }

    fun install(ip: String, open: Boolean = true) {
        val row = _rows.value[ip] ?: return
        if (row.busy) return
        edit(ip) { it.copy(step = InstallStep.SENDING, error = null, autoloadMissed = false, tileMissed = false, done = false, failedAt = null) }
        viewModelScope.launch {
            val payload = bundle.await()
            if (payload == null) {
                edit(ip) { it.copy(failedAt = it.step, step = null, error = R.string.install_error_bundle) }
                return@launch
            }
            if (!row.console.viaPldmgr && row.console.info == null) quietUntil = System.currentTimeMillis() + Installer.START_MS + Installer.LOADER_QUIET_MS
            val result = Installer.install(ip, payload, row.console.info, row.console.viaPldmgr) { step -> edit(ip) { it.copy(step = step) } }
            when (result) {
                is InstallResult.Failed -> edit(ip) { it.copy(failedAt = it.step, step = null, error = result.message) }
                is InstallResult.Done -> {
                    val state = if (result.info.version == payload.version) LanState.RUNNING else LanState.OUTDATED
                    edit(ip) {
                        it.copy(
                            console = it.console.copy(state = state, info = result.info),
                            step = null,
                            autoloadMissed = !result.autoload,
                            tileMissed = !result.tile,
                            done = true,
                        )
                    }
                    val id = store.saveLan(ip, result.info)
                    if (open) {
                        delay(Motion.SUCCESS_HOLD_MS)
                        edit(ip) { it.copy(done = false) }
                        openRequests.trySend(id)
                    }
                }
            }
        }
    }

    fun openLan(ip: String) {
        val info = _rows.value[ip]?.console?.info ?: return
        viewModelScope.launch { openRequests.trySend(store.saveLan(ip, info)) }
    }

    fun expectLogin() {
        wantLogin = true
    }

    fun takeLogin(): Boolean {
        val want = wantLogin
        wantLogin = false
        return want
    }

    fun addByIp(input: String) {
        val parsed = Addresses.parse(input)
        if (parsed == null) {
            _add.value = AddState.Failed(R.string.error_invalid_ip)
            return
        }
        addJob?.cancel()
        _add.value = AddState.Busy
        addJob = viewModelScope.launch {
            val (ip, port) = parsed
            val info = ConsoleProbe.discover(ip, port)
            _add.value = if (info == null) {
                AddState.Failed(R.string.error_offline)
            } else {
                AddState.Added(store.saveLan(ip, info))
            }
        }
    }

    fun resetAdd() {
        addJob?.cancel()
        _add.value = AddState.Idle
    }

    fun remove(id: String) {
        viewModelScope.launch { store.remove(id) }
    }

    suspend fun savePeer(probe: PeerProbe): String = store.savePeer(probe)

    fun signOut() = app.signOut()

    fun signIn(): String? {
        val s = status.value
        if (s.state == NodeState.NEEDS_LOGIN && s.loginUrl.isNotEmpty()) return s.loginUrl
        if (s.state == NodeState.NEEDS_LOGIN || s.state == NodeState.SIGNED_OUT) wantLogin = true
        if (s.state == NodeState.SIGNED_OUT) tailnet.reauthAsync()
        return null
    }

    companion object {
        const val LINK_HOLD_MS = 500L
        const val SAVED_PROBE_MS = 1_500
        const val STAGE_MIN_MS = 1_400L
        const val WAKE_MS = 60_000L
        const val WAKE_RETRY_MS = 6_000L
        const val TOOLS_MS = 45_000L

        @StringRes
        fun pairMessage(f: PairFailure): Int = when (f) {
            PairFailure.NO_ACCOUNT -> R.string.pair_no_account
            PairFailure.UNAVAILABLE -> R.string.pair_unavailable
            PairFailure.IN_USE -> R.string.pair_in_use
            PairFailure.WRONG_PIN -> R.string.pair_refused
            PairFailure.OFFLINE -> R.string.error_offline
            PairFailure.REFUSED -> R.string.pair_refused
            PairFailure.NEEDS_UPDATE -> R.string.pair_needs_update
        }

        private fun jailbreakStage(stage: JailbreakStage): LinkStage = when (stage) {
            JailbreakStage.WAKING -> LinkStage.WAKING
            JailbreakStage.RESTING -> LinkStage.RESTING
            JailbreakStage.CONNECTING -> LinkStage.CONNECTING
            JailbreakStage.FINDING -> LinkStage.FINDING
            JailbreakStage.STARTING -> LinkStage.STARTING
            JailbreakStage.JAILBREAKING -> LinkStage.JAILBREAKING
        }

        @StringRes
        private fun jailbreakMessage(f: JailbreakFailure): Int = when (f) {
            JailbreakFailure.UNREACHABLE -> R.string.error_offline
            JailbreakFailure.NO_WAKE -> R.string.wake_timeout
            JailbreakFailure.NO_REST -> R.string.jailbreak_no_rest
            JailbreakFailure.NOT_SIGNED_IN -> R.string.jailbreak_sign_in
            JailbreakFailure.IN_USE -> R.string.pair_in_use
            JailbreakFailure.LOGIN_PIN -> R.string.jailbreak_login_pin
            JailbreakFailure.NO_DECODER -> R.string.play_decoder
            JailbreakFailure.NO_STREAM -> R.string.play_failed
            JailbreakFailure.NO_PICTURE -> R.string.play_lost
            JailbreakFailure.NO_TILE -> R.string.jailbreak_no_tile
            JailbreakFailure.NO_PAGE -> R.string.jailbreak_no_page
            JailbreakFailure.NOT_STARTED -> R.string.jailbreak_failed
        }

        const val STALE_MS = 60_000L
        const val LIVE_MS = 10_000L
        val ROW_ORDER: Comparator<NetworkRow> = compareBy<NetworkRow>(
            { r ->
                when (r.console.shownState) {
                    LanState.RUNNING -> 0
                    LanState.OUTDATED -> 1
                    LanState.LOADER -> 2
                    LanState.NO_LOADER -> 3
                }
            },
            { r -> Subnet.toInt(r.console.ip)?.toLong()?.and(0xffffffffL) ?: Long.MAX_VALUE },
        )
    }
}
