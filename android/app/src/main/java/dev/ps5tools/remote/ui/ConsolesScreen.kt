package dev.ps5tools.remote.ui

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.animateContentSize
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.tween
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.ui.input.nestedscroll.nestedScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import dev.ps5tools.remote.R
import dev.ps5tools.remote.tailnet.NodeState
import kotlin.math.ceil
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.spring
import androidx.compose.animation.expandVertically
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.material.icons.filled.Lock
import androidx.compose.foundation.clickable
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.ui.graphics.Color
import dev.ps5tools.remote.tailnet.NodeStatus
import kotlinx.coroutines.delay

private const val NAV_SETTLE_MS = 600L

@OptIn(ExperimentalMaterial3Api::class)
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
    val consoles by vm.consoles.collectAsStateWithLifecycle()
    val remote by vm.remoteAccess.collectAsStateWithLifecycle()
    val status by vm.status.collectAsStateWithLifecycle()
    val error by vm.error.collectAsStateWithLifecycle()
    var shownError by remember { mutableStateOf<Int?>(null) }
    LaunchedEffect(error) { error?.let { shownError = it } }
    val signedIn by vm.signedIn.collectAsStateWithLifecycle()
    val probes by vm.probes.collectAsStateWithLifecycle()
    var adding by rememberSaveable { mutableStateOf(false) }
    var removingId by rememberSaveable { mutableStateOf<String?>(null) }
    val removing = consoles.firstOrNull { it.id == removingId }
    val bar = TopAppBarDefaults.pinnedScrollBehavior()
    var menu by remember { mutableStateOf(false) }

    val rows by vm.rows.collectAsStateWithLifecycle()
    val scan by vm.scan.collectAsStateWithLifecycle()
    val bundled by vm.bundled.collectAsStateWithLifecycle()
    val resting by vm.resting.collectAsStateWithLifecycle()
    val link by vm.link.collectAsStateWithLifecycle()
    var optionsKey by rememberSaveable { mutableStateOf<String?>(null) }

    LaunchedEffect(vm) {
        vm.loginUrls.collect { if (vm.takeLogin()) openInBrowser(context, it) }
    }
    LaunchedEffect(vm) { vm.opens.collect(onOpen) }
    LaunchedEffect(vm) { vm.scanIfStale() }
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    LaunchedEffect(vm, lifecycle) { lifecycle.repeatOnLifecycle(Lifecycle.State.STARTED) { vm.live() } }
    val checking = !scan.scanned
    val entries = remember(consoles, rows, status, probes, resting, checking) {
        HomeList.build(consoles, rows, if (status.state == NodeState.RUNNING) status.peers else emptyList(), probes, resting, checking)
    }

    Scaffold(
        modifier = Modifier.nestedScroll(bar.nestedScrollConnection),
        topBar = {
            TopAppBar(
                title = { Text(stringResource(R.string.app_name)) },
                scrollBehavior = bar,
                actions = {
                    IconButton(onClick = { menu = true }) {
                        Icon(Icons.Filled.MoreVert, contentDescription = stringResource(R.string.menu_more))
                    }
                    DropdownMenu(expanded = menu, onDismissRequest = { menu = false }) {
                        DropdownMenuItem(
                            text = { Text(stringResource(R.string.lan_scan)) },
                            enabled = !scan.scanning,
                            onClick = {
                                menu = false
                                vm.scan()
                            },
                        )
                        DropdownMenuItem(
                            text = { Text(stringResource(R.string.add_by_ip)) },
                            onClick = {
                                menu = false
                                adding = true
                            },
                        )
                        DropdownMenuItem(
                            text = { Text(stringResource(R.string.menu_setup)) },
                            onClick = {
                                menu = false
                                onSetup()
                            },
                        )
                        DropdownMenuItem(
                            text = { Text(stringResource(R.string.about)) },
                            onClick = {
                                menu = false
                                onAbout()
                            },
                        )
                    }
                },
            )
        },
    ) { padding ->
        var opening by remember { mutableStateOf<String?>(null) }
        LaunchedEffect(opening) {
            val key = opening ?: return@LaunchedEffect
            val entry = entries.firstOrNull { it.key == key }
            when {
                entry?.saved != null -> onOpen(entry.saved.id)
                entry?.probe != null -> onOpen(vm.savePeer(entry.probe))
                entry?.row != null -> vm.openLan(entry.row.console.ip)
            }
            delay(NAV_SETTLE_MS)
            opening = null
        }
        LazyColumn(
            modifier = Modifier.fillMaxSize().padding(padding),
            contentPadding = PaddingValues(bottom = 24.dp),
        ) {
            item(key = "consoles-head") {
                SectionHeader(stringResource(R.string.consoles)) {
                    val turn = remember { Animatable(0f) }
                    LaunchedEffect(scan.scanning) {
                        if (scan.scanning) {
                            turn.animateTo(turn.value + 360f * 600f, tween(600 * 1_100, easing = LinearEasing))
                        } else {
                            turn.animateTo(ceil(turn.value / 360f) * 360f, tween(420, easing = Motion.Ease))
                            turn.snapTo(0f)
                        }
                    }
                    IconButton(onClick = { vm.scan() }, enabled = !scan.scanning) {
                        Icon(
                            Icons.Filled.Refresh,
                            contentDescription = stringResource(R.string.lan_scan),
                            modifier = Modifier.graphicsLayer { rotationZ = turn.value },
                            tint = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }
                    IconButton(onClick = { adding = true }) {
                        Icon(Icons.Filled.Add, contentDescription = stringResource(R.string.add_by_ip), tint = MaterialTheme.colorScheme.onSurfaceVariant)
                    }
                }
            }
            if (entries.isEmpty()) {
                item(key = "empty") {
                    Column(
                        Modifier.animateItem().fillMaxWidth().padding(vertical = 16.dp),
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = Arrangement.spacedBy(12.dp),
                    ) {
                        ScanRadar(active = scan.scanning, found = emptyList(), modifier = Modifier.size(132.dp))
                        AnimatedVisibility(visible = !scan.scanning, enter = fadeIn(), exit = fadeOut()) {
                            Text(
                                stringResource(if (scan.noWifi) R.string.lan_no_wifi else R.string.consoles_empty),
                                style = MaterialTheme.typography.bodyMedium,
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                        }
                    }
                }
            }
            itemsIndexed(entries, key = { _, e -> e.key }) { index, entry ->
                ConsoleCard(
                    entry = entry,
                    bundled = bundled,
                    modifier = Modifier.animateItem().rise(index, entry.key, vm.risen),
                    opening = opening == entry.key,
                    onOpen = { if (opening == null) opening = entry.key },
                    onInstall = { entry.row?.let { vm.install(it.console.ip) } },
                    onLongPress = { optionsKey = entry.key },
                    onWake = entry.saved?.takeIf { it.rp != null && it.lanIp != null }?.let { saved -> { vm.wake(saved) } },
                    onJailbreak = { vm.jailbreak(entry) },
                )
            }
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
        }
    }

    LinkHost(link, onDismiss = vm::dismissLink, onConfirm = vm::confirmLink)

    val optionsEntry = optionsKey?.let { key -> entries.firstOrNull { it.key == key } }
    optionsEntry?.let { entry ->
        ConsoleOptionsSheet(
            entry = entry,
            onDismiss = { optionsKey = null },
            onPair = { vm.pair(entry) },
            onWake = { entry.saved?.let(vm::wake) },
            onRest = { entry.saved?.let(vm::rest) },
            onPlay = { entry.saved?.let { onPlay(it.id) } },
            onRemove = { entry.saved?.let { removingId = it.id } },
        )
    }

    removing?.let { console ->
        AlertDialog(
            onDismissRequest = { removingId = null },
            title = { Text(stringResource(R.string.remove_console, console.name)) },
            confirmButton = {
                TextButton(onClick = {
                    vm.remove(console.id)
                    removingId = null
                }) { Text(stringResource(R.string.remove)) }
            },
            dismissButton = {
                TextButton(onClick = { removingId = null }) { Text(stringResource(R.string.cancel)) }
            },
        )
    }

    if (adding) {
        AddConsoleDialog(vm, onDone = { id ->
            adding = false
            vm.resetAdd()
            if (id != null) onOpen(id)
        })
    }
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

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun ConsoleOptionsSheet(entry: HomeEntry, onDismiss: () -> Unit, onPair: () -> Unit, onWake: () -> Unit, onRest: () -> Unit, onPlay: () -> Unit, onRemove: () -> Unit) {
    val saved = entry.saved
    val canPair = entry.row?.console?.info != null
    val canWake = saved?.rp != null && saved.lanIp != null
    val canPlay = canWake && entry.reach == Reach.LOCAL
    val canRest = canPlay && entry.row?.console?.info != null
    ModalBottomSheet(onDismissRequest = onDismiss) {
        Column(Modifier.padding(bottom = 24.dp)) {
            Text(entry.name, style = MaterialTheme.typography.titleLarge, modifier = Modifier.padding(horizontal = 24.dp, vertical = 8.dp))
            val items = listOfNotNull(
                Triple(R.drawable.ic_gamepad, R.string.remote_play, onPlay).takeIf { canPlay },
                Triple(R.drawable.ic_link, if (saved?.rp != null) R.string.pair_again else R.string.pair_setup, onPair).takeIf { canPair },
                Triple(R.drawable.ic_power, R.string.wake, onWake).takeIf { canWake && !canRest },
                Triple(R.drawable.ic_rest, R.string.rest_mode, onRest).takeIf { canRest },
                Triple(R.drawable.ic_delete, R.string.remove, onRemove).takeIf { saved != null },
            )
            items.forEachIndexed { index, (icon, label, action) ->
                ListItem(
                    headlineContent = { Text(stringResource(label)) },
                    leadingContent = { Icon(painterResource(icon), contentDescription = null) },
                    colors = ListItemDefaults.colors(containerColor = Color.Transparent),
                    modifier = Modifier.rise(index).clickable {
                        onDismiss()
                        action()
                    },
                )
            }
        }
    }
}

@Composable
fun SectionHeader(title: String, action: @Composable () -> Unit = {}) {
    Row(
        modifier = Modifier.fillMaxWidth().padding(start = 16.dp, end = 8.dp, top = 16.dp, bottom = 4.dp).heightIn(min = 48.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(title, style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
        action()
    }
}

@Composable
fun AddConsoleDialog(vm: ConsolesViewModel, onDone: (String?) -> Unit) {
    val state by vm.add.collectAsStateWithLifecycle()
    var text by rememberSaveable { mutableStateOf("") }
    val added = state as? AddState.Added
    LaunchedEffect(added) {
        if (added != null) onDone(added.id)
    }
    val busy = remember(state) { state is AddState.Busy }
    AlertDialog(
        onDismissRequest = { onDone(null) },
        title = { Text(stringResource(R.string.add_by_ip)) },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                OutlinedTextField(
                    value = text,
                    onValueChange = { text = it },
                    label = { Text(stringResource(R.string.ip_address)) },
                    placeholder = { Text(stringResource(R.string.ip_placeholder)) },
                    singleLine = true,
                    enabled = !busy,
                    keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri),
                )
                when (val s = state) {
                    is AddState.Failed -> Text(stringResource(s.message), color = MaterialTheme.colorScheme.error)
                    AddState.Busy -> Text(stringResource(R.string.loading))
                    else -> {}
                }
            }
        },
        confirmButton = {
            TextButton(onClick = { vm.addByIp(text) }, enabled = !busy && text.isNotBlank()) {
                Text(stringResource(R.string.add))
            }
        },
        dismissButton = {
            TextButton(onClick = { onDone(null) }) { Text(stringResource(R.string.cancel)) }
        },
    )
}
