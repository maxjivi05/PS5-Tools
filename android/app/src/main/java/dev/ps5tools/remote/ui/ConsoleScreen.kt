package dev.ps5tools.remote.ui

import android.content.res.Configuration
import androidx.annotation.StringRes
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.slideOutVertically
import androidx.compose.animation.slideInVertically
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
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.consumeWindowInsets
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Build
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.filled.Lock
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.ShoppingCart
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledTonalIconButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LocalContentColor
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
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.painter.Painter
import androidx.compose.ui.graphics.vector.rememberVectorPainter
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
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
    val link by vm.link.collectAsStateWithLifecycle()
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
    LinkHost(link, onDismiss = vm::dismissLink)
}

@Composable
private fun TabsSwitch(tabs: List<ConsoleTab>, modifier: Modifier = Modifier, content: @Composable (List<ConsoleTab>) -> Unit) {
    AnimatedContent(
        targetState = tabs,
        modifier = modifier,
        contentKey = { list -> list.map { it.id } },
        transitionSpec = { fadeIn(tween(220, delayMillis = 60)) togetherWith fadeOut(tween(140)) },
        label = "tabs",
    ) { content(it) }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun ConsoleBar(ui: ConsoleUi, vm: ConsoleViewModel, onBack: () -> Unit) {
    Surface(color = MaterialTheme.colorScheme.surface) {
        Column(Modifier.windowInsetsPadding(WindowInsets.safeDrawing.only(WindowInsetsSides.Top + WindowInsetsSides.Horizontal))) {
            Row(Modifier.fillMaxWidth().height(BAR_HEIGHT), verticalAlignment = Alignment.CenterVertically) {
                IconButton(onClick = onBack, modifier = Modifier.padding(start = 4.dp)) {
                    Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = stringResource(R.string.back))
                }
                TabsSwitch(ui.tabs, Modifier.weight(1f)) { tabs ->
                    if (tabs.size <= 1) {
                        Box(Modifier.fillMaxWidth().height(BAR_HEIGHT).padding(start = 4.dp), contentAlignment = Alignment.CenterStart) {
                            SwapText(ui.name) {
                                Text(it, style = MaterialTheme.typography.titleLarge, maxLines = 1, overflow = TextOverflow.Ellipsis)
                            }
                        }
                    } else {
                        PrimaryScrollableTabRow(
                            selectedTabIndex = tabs.indexOf(ui.tab).coerceAtLeast(0),
                            edgePadding = 0.dp,
                            divider = {},
                            containerColor = MaterialTheme.colorScheme.surface,
                        ) {
                            tabs.forEach { tab ->
                                key(tab.id) {
                                    Tab(
                                        selected = ui.tab == tab,
                                        onClick = { vm.selectTab(tab) },
                                        modifier = Modifier.height(BAR_HEIGHT),
                                        unselectedContentColor = MaterialTheme.colorScheme.onSurfaceVariant,
                                        text = { Text(tabLabel(tab), maxLines = 1, overflow = TextOverflow.Ellipsis) },
                                    )
                                }
                            }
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
                Icon(Icons.AutoMirrored.Filled.ArrowBack, contentDescription = stringResource(R.string.back))
            }
        },
        windowInsets = WindowInsets.safeDrawing.only(WindowInsetsSides.Vertical + WindowInsetsSides.Start),
    ) {
        TabsSwitch(ui.tabs) { tabs ->
            Column(horizontalAlignment = Alignment.CenterHorizontally) {
                if (tabs.size > 1) tabs.forEach { tab ->
                    key(tab.id) {
                        NavigationRailItem(
                            selected = ui.tab == tab,
                            onClick = { vm.selectTab(tab) },
                            icon = { Icon(tabIcon(tab), contentDescription = null) },
                            label = { Text(tabLabel(tab), maxLines = 1, overflow = TextOverflow.Ellipsis) },
                        )
                    }
                }
            }
        }
        Spacer(Modifier.weight(1f))
        PlayAction(ui, vm)
        RouteMark(ui)
        UpdateAction(ui, vm, compact = true)
    }
}

@Composable
private fun ReconnectMark(visible: Boolean, waking: Boolean, modifier: Modifier) {
    AnimatedVisibility(visible = visible, modifier = modifier, enter = fadeIn() + slideInVertically { -it }, exit = fadeOut() + slideOutVertically { -it }) {
        Surface(
            shape = CircleShape,
            color = MaterialTheme.colorScheme.secondaryContainer,
            contentColor = MaterialTheme.colorScheme.onSecondaryContainer,
            shadowElevation = 6.dp,
        ) {
            Row(
                Modifier.padding(horizontal = 14.dp, vertical = 8.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                CircularProgressIndicator(Modifier.size(14.dp), strokeWidth = 1.5.dp, color = LocalContentColor.current)
                SwapText(stringResource(if (waking) R.string.link_waking else R.string.reconnecting)) {
                    Text(it, style = MaterialTheme.typography.labelLarge, maxLines = 1)
                }
            }
        }
    }
}

@Composable
private fun PlayAction(ui: ConsoleUi, vm: ConsoleViewModel) {
    AnimatedVisibility(visible = ui.phase == Phase.READY, enter = fadeIn() + scaleIn(), exit = fadeOut() + scaleOut()) {
        IconButton(onClick = vm::remotePlay) {
            Icon(painterResource(R.drawable.ic_gamepad), contentDescription = stringResource(R.string.remote_play))
        }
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
    val last = remember { arrayOfNulls<UpdateUi>(1) }
    ui.update?.let { last[0] = it }
    AnimatedVisibility(
        visible = ui.update != null,
        enter = fadeIn() + scaleIn(),
        exit = fadeOut() + scaleOut(),
        modifier = Modifier.padding(end = if (compact) 0.dp else 4.dp, bottom = if (compact) 8.dp else 0.dp),
    ) {
        val update = last[0] ?: return@AnimatedVisibility
        val label = stringResource(R.string.update_to, update.version)
        AnimatedContent(
            targetState = update.step != null,
            transitionSpec = { (fadeIn(tween(220)) + scaleIn(initialScale = 0.8f)) togetherWith (fadeOut(tween(120)) + scaleOut(targetScale = 0.8f)) },
            contentAlignment = Alignment.Center,
            label = "update",
        ) { running ->
            Box(Modifier.size(48.dp), contentAlignment = Alignment.Center) {
                if (running) {
                    InstallRing(update.step, InstallPhase.RUNNING, 28.dp, Modifier.semantics { contentDescription = label }, label = false)
                } else {
                    FilledTonalIconButton(onClick = vm::update) {
                        Icon(Icons.Filled.Refresh, contentDescription = label)
                    }
                }
            }
        }
    }
}

@Composable
private fun ConsoleBody(ui: ConsoleUi, vm: ConsoleViewModel, modifier: Modifier, onBack: () -> Unit) {
    val painted = remember { mutableStateMapOf<String, Boolean>() }
    val page = ui.pages[ui.tab]
    val loading = when (ui.phase) {
        Phase.RESOLVING -> true
        Phase.UNREACHABLE -> false
        Phase.READY -> ui.tab !in ui.failed && if (page == null) ui.message == null else painted[ui.tab.id] != true
    }
    Box(modifier) {
        if (ui.phase == Phase.READY || ui.pages.isNotEmpty()) Pages(ui, vm, onBack, painted)
        AnimatedVisibility(visible = loading, enter = fadeIn(tween(160)), exit = fadeOut(tween(Motion.PAGE_MS))) {
            LoadingSurface(ui.name)
        }
        AnimatedVisibility(visible = ui.phase == Phase.UNREACHABLE, enter = fadeIn(tween(220, delayMillis = 60)), exit = fadeOut(tween(120))) {
            Cover { Message(ui.message ?: R.string.error_offline, ui.fix, vm) }
        }
        ReconnectMark(ui.reconnecting || ui.waking, ui.waking, Modifier.align(Alignment.TopCenter).padding(top = 12.dp))
    }
}

@Composable
private fun Cover(content: @Composable () -> Unit) {
    Surface(Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.surface) {
        Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) { content() }
    }
}

@Composable
private fun LoadingSurface(name: String) {
    Cover {
        Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(16.dp)) {
            ScanRadar(active = true, found = emptyList(), modifier = Modifier.size(LOADING_RADAR))
            SwapText(name) {
                Text(it, style = MaterialTheme.typography.titleMedium, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
        }
    }
}

@Composable
private fun Pages(ui: ConsoleUi, vm: ConsoleViewModel, onBack: () -> Unit, painted: MutableMap<String, Boolean>) {
    val order = ui.tabs
    val target = order.indexOf(ui.tab).coerceAtLeast(0).toFloat()
    val position = animateFloatAsState(target, tween(Motion.PAGE_MS, easing = Motion.Ease), label = "pages")
    val shift = with(LocalDensity.current) { PAGE_SHIFT.toPx() }
    val slots = order.filter { it in ui.pages || it == ui.tab }
    Box(Modifier.fillMaxSize()) {
        slots.forEach { tab ->
            key(tab.id) {
                val index = rememberUpdatedState(order.indexOf(tab).toFloat())
                val near by remember { derivedStateOf { abs(index.value - position.value) < 0.999f } }
                val active = tab == ui.tab
                val page = ui.pages[tab]
                var crashes by remember { mutableIntStateOf(0) }
                DisposableEffect(Unit) { onDispose { painted.remove(tab.id) } }
                Box(
                    Modifier
                        .fillMaxSize()
                        .zIndex(if (active) 1f else 0f)
                        .graphicsLayer {
                            val offset = index.value - position.value
                            alpha = (1f - abs(offset)).coerceIn(0f, 1f)
                            translationX = offset * shift
                        },
                ) {
                    if (page != null) {
                        key(ui.generation, crashes) {
                            WebViewHost(
                                page.url,
                                onLoadFailed = { vm.onLoadFailed(tab) },
                                modifier = Modifier.fillMaxSize(),
                                reload = page.nonce,
                                visible = active || near,
                                onPainted = { painted[tab.id] = it },
                                onLink = vm::openLink,
                                storageKey = if (tab == ConsoleTab.ORBIT) Orbit.TOKEN_KEY else null,
                                onStorage = vm::onOrbitStorage,
                                phoneSignIn = tab == ConsoleTab.PS5TOOLS,
                                active = active,
                                onExit = onBack,
                                onRemotePlay = if (tab == ConsoleTab.PS5TOOLS) vm::remotePlay else null,
                                onGone = { crashes++ },
                            )
                        }
                    }
                    val failed = tab in ui.failed
                    val missing = page == null && active && ui.message != null
                    AnimatedVisibility(visible = failed || missing, enter = fadeIn(tween(220, delayMillis = 60)), exit = fadeOut(tween(120))) {
                        Cover { Message(if (failed) R.string.connection_lost else ui.message ?: R.string.error_offline, null, vm) }
                    }
                }
            }
        }
    }
}

@Composable
private fun Message(@StringRes message: Int, fix: Fix?, vm: ConsoleViewModel) {
    Column(
        modifier = Modifier.padding(24.dp).rise(),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(16.dp),
    ) {
        Text(stringResource(message), textAlign = TextAlign.Center)
        when (fix) {
            Fix.TURN_ON -> PressButton(onClick = vm::fix) { Text(stringResource(R.string.turn_on_remote)) }
            Fix.SIGN_IN -> PressButton(onClick = vm::fix) { Text(stringResource(R.string.sign_in_tailscale)) }
            null -> {}
        }
        if (fix == null) {
            PressButton(onClick = vm::retry) { Text(stringResource(R.string.retry)) }
        } else {
            OutlinedButton(onClick = vm::retry) { Text(stringResource(R.string.retry)) }
        }
    }
}

private val BAR_HEIGHT = 56.dp
private val PAGE_SHIFT = 48.dp
private val LOADING_RADAR = 112.dp
private const val WIDE_MAX_HEIGHT_DP = 600

@Composable
private fun tabLabel(tab: ConsoleTab): String = when (tab.id) {
    ConsoleTab.PS5TOOLS.id -> stringResource(R.string.tab_ps5tools)
    ORBIT_SERVICE -> stringResource(R.string.tab_orbit)
    PLDMGR_SERVICE -> stringResource(R.string.tab_pldmgr)
    else -> tab.name.substringBefore(" (").ifBlank { stringResource(R.string.tab_port, tab.port) }
}

@Composable
private fun tabIcon(tab: ConsoleTab): Painter = when (tab.id) {
    ConsoleTab.PS5TOOLS.id -> rememberVectorPainter(Icons.Filled.Home)
    ORBIT_SERVICE -> rememberVectorPainter(Icons.Filled.ShoppingCart)
    PLDMGR_SERVICE -> rememberVectorPainter(Icons.Filled.Build)
    else -> painterResource(R.drawable.ic_web)
}
