package dev.ps5tools.remote.ui

import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import dev.ps5tools.remote.App
import dev.ps5tools.remote.data.PayloadBundle
import dev.ps5tools.remote.data.PeerProbe
import dev.ps5tools.remote.data.localLink
import dev.ps5tools.remote.play.CodecPilot
import dev.ps5tools.remote.tailnet.NodeState
import dev.ps5tools.remote.tailnet.NodeStatus
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.stateIn

class ConsolesViewModel(private val app: App) : ViewModel() {
    private val store = app.store
    private val tailnet = app.tailnet

    val home = ConsoleHome(viewModelScope, store, app::localLink, app.network.changes, ::CodecPilot) { PayloadBundle.load(app.assets::open) }

    val remoteAccess: StateFlow<Boolean?> = app.remote
    val probes: StateFlow<List<PeerProbe>> = store.peerProbes.stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), emptyList())
    val status: StateFlow<NodeStatus> = tailnet.status
    val error: StateFlow<Int?> = tailnet.error
    val signedIn: StateFlow<Boolean> = tailnet.signedIn
    val loginUrls: SharedFlow<String> = tailnet.loginUrls
    private var wantLogin = false

    fun expectLogin() {
        wantLogin = true
    }

    fun takeLogin(): Boolean {
        val want = wantLogin
        wantLogin = false
        return want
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
}
