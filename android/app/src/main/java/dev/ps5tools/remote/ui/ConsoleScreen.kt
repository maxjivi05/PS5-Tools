package dev.ps5tools.remote.ui

import android.content.res.Configuration
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.consumeWindowInsets
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Build
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.filled.Lock
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.ShoppingCart
import androidx.compose.material.icons.filled.Star
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledTonalIconButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationRail
import androidx.compose.material3.NavigationRailItem
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.PrimaryScrollableTabRow
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Surface
import androidx.compose.material3.Tab
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.zIndex
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.ORBIT_SERVICE
import dev.ps5tools.remote.data.Orbit
import dev.ps5tools.remote.data.PLDMGR_SERVICE
import dev.ps5tools.remote.data.RouteKind
import kotlin.math.abs

@Composable
fun ConsoleScreen(vm: ConsoleViewModel, onBack: () -> Unit, onPlay: (String) -> Unit) {
    val ui by vm.ui.collectAsStateWithLifecycle()
    val context = LocalContext.current
    val snackbar = remember { SnackbarHostState() }
    LaunchedEffect(vm) { vm.logins.collect { openInBrowser(context, it) } }
    LaunchedEffect(vm) { vm.plays.collect(onPlay) }
    LaunchedEffect(vm) {
        vm.notices.collect { n -> snackbar.showSnackbar(if (n.arg != null) context.getString(n.text, n.arg) else context.getString(n.text)) }
    }
    val config = LocalConfiguration.current
    val wide = config.orientation == Configuration.ORIENTATION_LANDSCAPE && config.screenHeightDp < WIDE_MAX_HEIGHT_DP
    Scaffold(
        snackbarHost = { SnackbarHost(snackbar) },
        topBar = { if (!wide) ConsoleBar(ui, vm, onBack) },
        contentWindowInsets = if (wide) WindowInsets.safeDrawing.only(WindowInsetsSides.Vertical + WindowInsetsSides.End) else WindowInsets.safeDrawing,
    ) { padding ->
        Row(Modifier.fillMaxSize()) {
            if (wide) ConsoleRail(ui, vm, onBack)
            ConsoleBody(ui, vm, Modifier.weight(1f).fillMaxHeight().padding(padding).consumeWindowInsets(padding).imePadding(), onBack)
        }
    }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun ConsoleBar(ui: ConsoleUi, vm: ConsoleViewModel, onBack: () -> Unit) {
    Surface(color = MaterialTheme.colorScheme.surface) {
        Column(Modifier.windowInsetsPadding(WindowInsets.safeDrawing.only(WindowInsetsSides.Top + WindowInsetsSides.Horizontal))) {
            Row(Modifier.fillMaxWidth().height(BAR_HEIGHT), verticalAlignment = Alignment.CenterVertically) {
                IconButton(onClick = onBack, modifier = Modifier.padding(start = 4.dp)) {
                    Icon(Icons.Filled.Close, contentDescription = stringResource(R.string.close))
                }
                val tabs = ui.tabs
                Box(Modifier.weight(1f)) {
                    PrimaryScrollableTabRow(
                        selectedTabIndex = tabs.indexOf(ui.tab).coerceAtLeast(0),
                        edgePadding = 0.dp,
                        divider = {},
                        containerColor = MaterialTheme.colorScheme.surface,
                    ) {
                        tabs.forEach { tab ->
                            Tab(
                                selected = ui.tab == tab,
                                onClick = { vm.selectTab(tab) },
                                modifier = Modifier.height(BAR_HEIGHT),
                                text = { Text(tabLabel(tab), maxLines = 1, overflow = TextOverflow.Ellipsis) },
                            )
                        }
                    }
                }
                PlayAction(ui, vm)
                RouteMark(ui)
                UpdateAction(ui, vm, compact = false)
            }
            HorizontalDivider()
        }
    }
}

@Composable
private fun ConsoleRail(ui: ConsoleUi, vm: ConsoleViewModel, onBack: () -> Unit) {
    NavigationRail(
        header = {
            IconButton(onClick = onBack) {
                Icon(Icons.Filled.Close, contentDescription = stringResource(R.string.close))
            }
        },
        windowInsets = WindowInsets.safeDrawing.only(WindowInsetsSides.Vertical + WindowInsetsSides.Start),
    ) {
        if (ui.tabs.size > 1) ui.tabs.forEach { tab ->
            NavigationRailItem(
                selected = ui.tab == tab,
                onClick = { vm.selectTab(tab) },
                icon = { Icon(tabIcon(tab), contentDescription = null) },
                label = { Text(tabLabel(tab), maxLines = 1, overflow = TextOverflow.Ellipsis) },
            )
        }
        Spacer(Modifier.weight(1f))
        PlayAction(ui, vm)
        RouteMark(ui)
        UpdateAction(ui, vm, compact = true)
    }
}

@Composable
private fun PlayAction(ui: ConsoleUi, vm: ConsoleViewModel) {
    if (ui.phase != Phase.READY) return
    IconButton(onClick = vm::remotePlay) {
        Icon(painterResource(R.drawable.ic_gamepad), contentDescription = stringResource(R.string.remote_play))
    }
}

@Composable
private fun RouteMark(ui: ConsoleUi) {
    AnimatedVisibility(visible = ui.route?.kind == RouteKind.TAILNET, enter = fadeIn() + scaleIn(), exit = fadeOut() + scaleOut()) {
        Icon(
            Icons.Filled.Lock,
            contentDescription = stringResource(R.string.route_tailnet),
            tint = MaterialTheme.colorScheme.primary,
            modifier = Modifier.padding(horizontal = 12.dp, vertical = 8.dp).size(18.dp),
        )
    }
}

@Composable
private fun UpdateAction(ui: ConsoleUi, vm: ConsoleViewModel, compact: Boolean) {
    val update = ui.update ?: return
    val label = stringResource(R.string.update_to, update.version)
    when {
        update.step != null -> CircularProgressIndicator(Modifier.padding(12.dp).size(20.dp), strokeWidth = 2.dp)
        compact -> FilledTonalIconButton(onClick = vm::update, modifier = Modifier.padding(bottom = 8.dp)) {
            Icon(Icons.Filled.Refresh, contentDescription = label)
        }
        else -> TextButton(onClick = vm::update) { Text(label, maxLines = 1) }
    }
}

@Composable
private fun ConsoleBody(ui: ConsoleUi, vm: ConsoleViewModel, modifier: Modifier, onBack: () -> Unit) {
    val pane = when {
        ui.phase == Phase.RESOLVING -> Pane.LOADING
        ui.phase == Phase.READY && ui.url != null -> Pane.WEB
        else -> Pane.MESSAGE
    }
    AnimatedContent(
        targetState = pane,
        transitionSpec = { fadeIn(tween(220, delayMillis = 60)) togetherWith fadeOut(tween(120)) },
        modifier = modifier,
        label = "console",
    ) { shown ->
        Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
            when (shown) {
                Pane.LOADING -> CircularProgressIndicator()
                Pane.WEB -> Pages(ui, vm, onBack)
                Pane.MESSAGE -> Message(ui, vm)
            }
        }
    }
}

@Composable
private fun Pages(ui: ConsoleUi, vm: ConsoleViewModel, onBack: () -> Unit) {
    val order = ui.tabs
    val target = order.indexOf(ui.tab).coerceAtLeast(0).toFloat()
    val position by animateFloatAsState(target, tween(Motion.PAGE_MS, easing = Motion.Ease), label = "pages")
    val shift = with(LocalDensity.current) { PAGE_SHIFT.toPx() }
    Box(Modifier.fillMaxSize()) {
        ui.pages.forEach { (tab, url) ->
            key(tab, ui.generation) {
                val active = tab == ui.tab
                val offset = order.indexOf(tab) - position
                WebViewHost(
                    url,
                    onLoadFailed = vm::onLoadFailed,
                    modifier = Modifier
                        .fillMaxSize()
                        .zIndex(if (active) 1f else 0f)
                        .graphicsLayer {
                            alpha = (1f - abs(offset)).coerceIn(0f, 1f)
                            translationX = offset * shift
                        },
                    storageKey = if (tab == ConsoleTab.ORBIT) Orbit.TOKEN_KEY else null,
                    onStorage = vm::onOrbitStorage,
                    phoneSignIn = tab == ConsoleTab.PS5TOOLS,
                    active = active,
                    onExit = onBack,
                    onRemotePlay = if (tab == ConsoleTab.PS5TOOLS) vm::remotePlay else null,
                )
            }
        }
    }
}

@Composable
private fun Message(ui: ConsoleUi, vm: ConsoleViewModel) {
    val message = ui.message ?: if (ui.phase == Phase.LOST) R.string.connection_lost else R.string.error_offline
    Column(
        modifier = Modifier.padding(24.dp).rise(),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(16.dp),
    ) {
        Text(stringResource(message), textAlign = TextAlign.Center)
        when (ui.fix) {
            Fix.TURN_ON -> PressButton(onClick = vm::fix) { Text(stringResource(R.string.turn_on_remote)) }
            Fix.SIGN_IN -> PressButton(onClick = vm::fix) { Text(stringResource(R.string.sign_in_tailscale)) }
            null -> {}
        }
        if (ui.fix == null) {
            PressButton(onClick = vm::retry) { Text(stringResource(R.string.retry)) }
        } else {
            OutlinedButton(onClick = vm::retry) { Text(stringResource(R.string.retry)) }
        }
    }
}

private enum class Pane { LOADING, WEB, MESSAGE }

private val BAR_HEIGHT = 56.dp
private val PAGE_SHIFT = 48.dp
private const val WIDE_MAX_HEIGHT_DP = 600

@Composable
private fun tabLabel(tab: ConsoleTab): String = when (tab.id) {
    ConsoleTab.PS5TOOLS.id -> stringResource(R.string.tab_ps5tools)
    ORBIT_SERVICE -> stringResource(R.string.tab_orbit)
    PLDMGR_SERVICE -> stringResource(R.string.tab_pldmgr)
    else -> tab.name.substringBefore(" (").ifBlank { stringResource(R.string.tab_port, tab.port) }
}

private fun tabIcon(tab: ConsoleTab): ImageVector = when (tab.id) {
    ConsoleTab.PS5TOOLS.id -> Icons.Filled.Home
    ORBIT_SERVICE -> Icons.Filled.ShoppingCart
    PLDMGR_SERVICE -> Icons.Filled.Build
    else -> Icons.Filled.Star
}
