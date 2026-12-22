package dev.ps5tools.remote.ui

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.animateContentSize
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Lock
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import dev.ps5tools.remote.R
import dev.ps5tools.remote.tailnet.NodeState
import dev.ps5tools.remote.tailnet.NodeStatus

@Composable
fun ConsolesScreen(
    vm: ConsolesViewModel,
    onOpen: (String) -> Unit,
    onPlay: (String) -> Unit,
    onAbout: () -> Unit,
    onSetup: () -> Unit,
    onRemoteAccess: (Boolean) -> Unit,
) {
    val context = LocalContext.current
    val remote by vm.remoteAccess.collectAsStateWithLifecycle()
    val status by vm.status.collectAsStateWithLifecycle()
    val error by vm.error.collectAsStateWithLifecycle()
    var shownError by remember { mutableStateOf<Int?>(null) }
    LaunchedEffect(error) { error?.let { shownError = it } }
    val signedIn by vm.signedIn.collectAsStateWithLifecycle()
    val probes by vm.probes.collectAsStateWithLifecycle()

    LaunchedEffect(vm) {
        vm.loginUrls.collect { if (vm.takeLogin()) openInBrowser(context, it) }
    }

    HomeScreen(
        home = vm.home,
        onOpen = onOpen,
        onLink = { openInBrowser(context, it) },
        onAbout = onAbout,
        onSetup = onSetup,
        onPlay = onPlay,
        peers = if (status.state == NodeState.RUNNING) status.peers else emptyList(),
        probes = probes,
        savePeer = vm::savePeer,
        footer = {
            item(key = "remote") {
                RemoteAccessCard(
                    on = remote,
                    status = status,
                    error = error ?: shownError,
                    showError = error != null,
                    signedIn = signedIn,
                    onToggle = { want ->
                        if (want && !signedIn) vm.expectLogin()
                        onRemoteAccess(want)
                    },
                    onSignIn = { vm.signIn()?.let { openInBrowser(context, it) } },
                    onSignOut = { vm.signOut() },
                    modifier = Modifier.animateItem().padding(top = 16.dp),
                )
            }
        },
    )
}

@Composable
private fun RemoteAccessCard(
    on: Boolean?,
    status: NodeStatus,
    error: Int?,
    showError: Boolean,
    signedIn: Boolean,
    onToggle: (Boolean) -> Unit,
    onSignIn: () -> Unit,
    onSignOut: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val running = status.state == NodeState.RUNNING
    val tint by animateColorAsState(
        if (running) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurfaceVariant,
        tween(400),
        label = "remote-tint",
    )
    RowCard(modifier) {
        Column(
            Modifier.padding(start = 16.dp, end = 12.dp, top = 12.dp, bottom = 12.dp).animateContentSize(spring(dampingRatio = 0.86f, stiffness = 380f)),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                Icon(Icons.Filled.Lock, contentDescription = null, tint = tint, modifier = Modifier.size(24.dp))
                Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(2.dp)) {
                    Text(stringResource(R.string.remote_access), style = MaterialTheme.typography.titleMedium)
                    val stateText = stringResource(stateLabel(status.state))
                    SwapText(if (running && status.selfName.isNotEmpty()) stringResource(R.string.peer_line, stateText, status.selfName) else stateText) {
                        Text(it, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                    }
                }
                on?.let { Switch(checked = it, onCheckedChange = onToggle) }
            }
            AnimatedVisibility(visible = showError && error != null, enter = fadeIn() + expandVertically(), exit = fadeOut() + shrinkVertically()) {
                if (error != null) {
                    Text(stringResource(tailnetError(error), error), color = MaterialTheme.colorScheme.error, style = MaterialTheme.typography.bodySmall)
                }
            }
            val needsLogin = status.state == NodeState.NEEDS_LOGIN || status.state == NodeState.SIGNED_OUT
            AnimatedVisibility(visible = on == true && (needsLogin || signedIn), enter = fadeIn() + expandVertically(), exit = fadeOut() + shrinkVertically()) {
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    if (needsLogin) {
                        PressButton(onClick = onSignIn) { Text(stringResource(R.string.sign_in_tailscale)) }
                    } else if (signedIn) {
                        TextButton(onClick = onSignOut) { Text(stringResource(R.string.sign_out)) }
                    }
                }
            }
        }
    }
}
