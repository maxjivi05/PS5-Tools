package dev.ps5tools.remote.ui

import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Close
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.repeatOnLifecycle
import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.InstallStep

private const val PAGE_WELCOME = 0
private const val PAGE_FIND = 1
private const val PAGE_INSTALL = 2
private const val PAGES = 3

@Composable
fun SetupScreen(home: ConsoleHome, onFinish: (String?) -> Unit) {
    val context = LocalContext.current
    var page by rememberSaveable { mutableIntStateOf(PAGE_WELCOME) }
    var target by rememberSaveable { mutableStateOf<String?>(null) }
    var adding by rememberSaveable { mutableStateOf(false) }
    val rows by home.rows.collectAsStateWithLifecycle()
    val scan by home.scan.collectAsStateWithLifecycle()
    val bundled by home.bundled.collectAsStateWithLifecycle()
    val consoles by home.consoles.collectAsStateWithLifecycle()
    val link by home.link.collectAsStateWithLifecycle()
    val row = rows.firstOrNull { it.console.ip == target }
    val finish: (String?) -> Unit = { id ->
        home.finishSetup()
        onFinish(id)
    }

    LaunchedEffect(home) { home.opens.collect { finish(it) } }
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    LaunchedEffect(home, page, lifecycle) {
        if (page == PAGE_FIND) lifecycle.repeatOnLifecycle(Lifecycle.State.STARTED) { home.follow() }
    }
    LaunchedEffect(page, row == null, scan.scanning) {
        if (page == PAGE_INSTALL && row == null && !scan.scanning) page = PAGE_FIND
    }
    BackHandler(enabled = page != PAGE_WELCOME) {
        if (row?.busy != true) page = if (page == PAGE_INSTALL) PAGE_FIND else page - 1
    }

    Surface(Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.surface) {
        Column(Modifier.fillMaxSize().safeDrawingPadding()) {
            Row(
                Modifier.fillMaxWidth().padding(start = 24.dp, end = 12.dp, top = 8.dp).heightIn(min = 48.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                PageDots(page, Modifier.weight(1f))
                AnimatedVisibility(visible = page != PAGE_INSTALL || row?.error != null, enter = fadeIn(), exit = fadeOut()) {
                    TextButton(onClick = { finish(null) }) { Text(stringResource(R.string.setup_skip)) }
                }
            }
            AnimatedContent(
                targetState = page,
                modifier = Modifier.weight(1f),
                transitionSpec = {
                    val forward = targetState > initialState
                    (fadeIn(tween(Motion.PAGE_MS, delayMillis = 60)) +
                        slideInHorizontally(tween(Motion.PAGE_MS, easing = Motion.Ease)) { if (forward) it / 5 else -it / 5 }) togetherWith
                        (fadeOut(tween(Motion.PAGE_MS / 2)) +
                            slideOutHorizontally(tween(Motion.PAGE_MS, easing = Motion.Ease)) { if (forward) -it / 8 else it / 8 })
                },
                label = "setup-page",
            ) { shown ->
                when (shown) {
                    PAGE_WELCOME -> WelcomePage(onStart = { page = PAGE_FIND })
                    PAGE_FIND -> FindPage(
                        entries = rows.map { r -> HomeList.lan(r, consoles.firstOrNull { it.lanIp == r.console.ip }) },
                        scan = scan,
                        bundled = bundled,
                        onScan = { home.scan() },
                        onAdd = { adding = true },
                        onInstall = { ip ->
                            if (rows.any { it.busy }) return@FindPage
                            target = ip
                            page = PAGE_INSTALL
                            home.install(ip, open = false)
                        },
                        onOpen = { home.openLan(it) },
                        onJailbreak = { home.jailbreak(it) },
                        onLink = { openInBrowser(context, it) },
                    )
                    else -> InstallPage(
                        row = row,
                        onOpen = { row?.let { home.openLan(it.console.ip) } },
                        onRetry = { if (row?.busy != true) target?.let { home.install(it, open = false) } },
                        onBack = { page = PAGE_FIND },
                    )
                }
            }
        }
    }

    LinkHost(link, onDismiss = home::dismissLink, onConfirm = home::confirmLink)

    if (adding) {
        AddConsoleDialog(home, onDone = { id ->
            adding = false
            home.resetAdd()
            if (id != null) finish(id)
        })
    }
}

@Composable
private fun PageDots(page: Int, modifier: Modifier) {
    Row(modifier, horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
        repeat(PAGES) { index ->
            val width by animateDpAsState(if (index == page) 28.dp else 8.dp, spring(dampingRatio = 0.7f, stiffness = 500f), label = "dot")
            val alpha by animateFloatAsState(if (index <= page) 1f else 0.3f, tween(240), label = "dot-alpha")
            Box(
                Modifier
                    .height(8.dp)
                    .width(width)
                    .graphicsLayer { this.alpha = alpha }
                    .clip(CircleShape)
                    .background(MaterialTheme.colorScheme.primary),
            )
        }
    }
}

@Composable
private fun CenteredPage(bottom: @Composable () -> Unit, content: @Composable ColumnScope.() -> Unit) {
    BoxWithConstraints(Modifier.fillMaxSize()) {
        Column(
            Modifier.verticalScroll(rememberScrollState()).heightIn(min = maxHeight).fillMaxWidth().padding(horizontal = 28.dp, vertical = 16.dp),
            verticalArrangement = Arrangement.SpaceBetween,
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            Spacer(Modifier.height(1.dp))
            Column(Modifier.padding(vertical = 16.dp), horizontalAlignment = Alignment.CenterHorizontally, content = content)
            bottom()
        }
    }
}

@Composable
private fun WelcomePage(onStart: () -> Unit) {
    CenteredPage(
        bottom = {
            PressButton(onClick = onStart, modifier = Modifier.fillMaxWidth().heightIn(min = 56.dp).rise(5)) {
                Text(stringResource(R.string.setup_start))
            }
        },
    ) {
        ScanRadar(active = true, found = emptyList(), modifier = Modifier.size(220.dp).rise(0))
        Spacer(Modifier.height(36.dp))
        Text(
            stringResource(R.string.setup_welcome_title),
            style = MaterialTheme.typography.headlineMedium,
            textAlign = TextAlign.Center,
            modifier = Modifier.rise(1),
        )
        Spacer(Modifier.height(24.dp))
        Column(verticalArrangement = Arrangement.spacedBy(14.dp)) {
            listOf(R.string.setup_point_install, R.string.setup_point_backup, R.string.setup_point_remote).forEachIndexed { index, text ->
                Row(Modifier.rise(2 + index), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                    Box(
                        Modifier.size(28.dp).clip(CircleShape).background(MaterialTheme.colorScheme.primaryContainer),
                        contentAlignment = Alignment.Center,
                    ) {
                        Icon(Icons.Filled.Check, contentDescription = null, modifier = Modifier.size(18.dp), tint = MaterialTheme.colorScheme.onPrimaryContainer)
                    }
                    Text(stringResource(text), style = MaterialTheme.typography.bodyLarge)
                }
            }
        }
    }
}

@Composable
private fun FindPage(
    entries: List<HomeEntry>,
    scan: NetworkScan,
    bundled: String?,
    onScan: () -> Unit,
    onAdd: () -> Unit,
    onInstall: (String) -> Unit,
    onOpen: (String) -> Unit,
    onJailbreak: (HomeEntry) -> Unit,
    onLink: (String) -> Unit,
) {
    val title = when {
        scan.noWifi -> stringResource(R.string.lan_no_wifi)
        entries.isNotEmpty() -> stringResource(R.string.setup_find_found)
        scan.scanning || !scan.scanned -> stringResource(R.string.setup_find_scanning)
        else -> stringResource(R.string.lan_empty)
    }
    val idle = !scan.scanning && scan.scanned
    val radar by animateDpAsState(if (entries.isEmpty()) 240.dp else 148.dp, spring(dampingRatio = 0.82f, stiffness = 260f), label = "radar-size")
    Column(Modifier.fillMaxSize(), horizontalAlignment = Alignment.CenterHorizontally) {
        Spacer(Modifier.height(12.dp))
        ScanRadar(active = scan.scanning, found = entries.mapNotNull { it.row?.console?.ip }, modifier = Modifier.size(radar).rise(0))
        Spacer(Modifier.height(20.dp))
        SwapText(title, Modifier.padding(horizontal = 28.dp).rise(1)) {
            Text(it, style = MaterialTheme.typography.headlineSmall, textAlign = TextAlign.Center)
        }
        AnimatedVisibility(visible = idle && entries.isEmpty() && !scan.noWifi, enter = fadeIn(tween(300)), exit = fadeOut(tween(150))) {
            Text(
                stringResource(R.string.setup_find_hint),
                style = MaterialTheme.typography.bodyLarge,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                textAlign = TextAlign.Center,
                modifier = Modifier.padding(start = 36.dp, end = 36.dp, top = 10.dp),
            )
        }
        Spacer(Modifier.height(12.dp))
        LazyColumn(Modifier.weight(1f).fillMaxWidth()) {
            items(entries, key = { it.key }) { entry ->
                NetworkConsoleRow(
                    entry = entry,
                    bundled = bundled,
                    modifier = Modifier.animateItem(fadeInSpec = tween(320), placementSpec = spring(dampingRatio = 0.8f, stiffness = 300f)),
                    onInstall = { entry.row?.let { onInstall(it.console.ip) } },
                    onOpen = { entry.row?.let { onOpen(it.console.ip) } },
                    onJailbreak = { onJailbreak(entry) },
                    onLink = onLink,
                )
            }
        }
        Row(
            Modifier.fillMaxWidth().padding(horizontal = 28.dp, vertical = 16.dp).rise(2),
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            OutlinedButton(onClick = onAdd, modifier = Modifier.weight(1f).heightIn(min = 52.dp)) {
                Text(stringResource(R.string.add_by_ip))
            }
            PressButton(onClick = onScan, enabled = !scan.scanning, modifier = Modifier.weight(1f).heightIn(min = 52.dp)) {
                Text(stringResource(R.string.lan_scan))
            }
        }
    }
}

@Composable
private fun InstallPage(row: NetworkRow?, onOpen: () -> Unit, onRetry: () -> Unit, onBack: () -> Unit) {
    val phase = row?.phase ?: InstallPhase.RUNNING
    val title = when (phase) {
        InstallPhase.DONE -> stringResource(R.string.setup_done_title)
        InstallPhase.FAILED -> stringResource(R.string.setup_failed_title)
        InstallPhase.RUNNING -> stringResource(R.string.setup_installing_title)
    }
    val haptics = LocalHapticFeedback.current
    LaunchedEffect(phase) {
        if (phase != InstallPhase.RUNNING) haptics.performHapticFeedback(HapticFeedbackType.LongPress)
    }
    val view = LocalView.current
    DisposableEffect(view, phase) {
        view.keepScreenOn = phase == InstallPhase.RUNNING
        onDispose { view.keepScreenOn = false }
    }
    CenteredPage(
        bottom = {
            AnimatedContent(
                targetState = phase,
                transitionSpec = { fadeIn(tween(280, delayMillis = 120)) togetherWith fadeOut(tween(140)) },
                label = "install-actions",
            ) { shown ->
                Row(Modifier.fillMaxWidth().heightIn(min = 56.dp), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    when (shown) {
                        InstallPhase.DONE -> PressButton(onClick = onOpen, modifier = Modifier.weight(1f).heightIn(min = 56.dp)) {
                            Text(stringResource(R.string.setup_open))
                        }
                        InstallPhase.FAILED -> {
                            OutlinedButton(onClick = onBack, modifier = Modifier.weight(1f).heightIn(min = 56.dp)) {
                                Text(stringResource(R.string.back))
                            }
                            PressButton(onClick = onRetry, modifier = Modifier.weight(1f).heightIn(min = 56.dp)) {
                                Text(stringResource(R.string.setup_retry))
                            }
                        }
                        InstallPhase.RUNNING -> {}
                    }
                }
            }
        },
    ) {
        InstallRing(row?.step, phase, 200.dp, Modifier.rise(0))
        Spacer(Modifier.height(28.dp))
        SwapText(title, Modifier.rise(1)) {
            Text(it, style = MaterialTheme.typography.headlineSmall, textAlign = TextAlign.Center)
        }
        row?.let {
            Text(
                it.console.label,
                style = MaterialTheme.typography.bodyLarge,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(top = 4.dp).rise(1),
            )
        }
        Spacer(Modifier.height(24.dp))
        Column(Modifier.rise(2), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            InstallStep.entries.forEach { step ->
                StepLine(step, current = row?.step, failedAt = row?.failedAt, phase = phase)
            }
        }
        AnimatedVisibility(visible = phase != InstallPhase.RUNNING && (row?.error != null || row?.note != null), enter = fadeIn(tween(300)), exit = fadeOut()) {
            Text(
                stringResource(row?.error ?: row?.note ?: R.string.install_done),
                style = MaterialTheme.typography.bodyMedium,
                color = if (row?.error != null) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.onSurfaceVariant,
                textAlign = TextAlign.Center,
                modifier = Modifier.padding(top = 20.dp),
            )
        }
    }
}

private enum class StepState { PENDING, ACTIVE, DONE, FAILED }

@Composable
private fun StepLine(step: InstallStep, current: InstallStep?, failedAt: InstallStep?, phase: InstallPhase) {
    val state = when {
        phase == InstallPhase.DONE -> StepState.DONE
        failedAt != null && step == failedAt -> StepState.FAILED
        failedAt != null && step.ordinal < failedAt.ordinal -> StepState.DONE
        current == null -> StepState.PENDING
        step.ordinal < current.ordinal -> StepState.DONE
        step == current -> StepState.ACTIVE
        else -> StepState.PENDING
    }
    val alpha by animateFloatAsState(if (state == StepState.PENDING) 0.45f else 1f, tween(260), label = "step-alpha")
    Row(
        Modifier.graphicsLayer { this.alpha = alpha },
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(14.dp),
    ) {
        AnimatedContent(
            targetState = state,
            transitionSpec = { (fadeIn(tween(200)) + scaleIn(Motion.Pop, initialScale = 0.5f)) togetherWith fadeOut(tween(120)) },
            label = "step-mark",
        ) { shown ->
            Box(Modifier.size(24.dp), contentAlignment = Alignment.Center) {
                when (shown) {
                    StepState.DONE -> Box(
                        Modifier.size(24.dp).clip(CircleShape).background(MaterialTheme.colorScheme.primary),
                        contentAlignment = Alignment.Center,
                    ) {
                        Icon(Icons.Filled.Check, contentDescription = null, modifier = Modifier.size(16.dp), tint = MaterialTheme.colorScheme.onPrimary)
                    }
                    StepState.FAILED -> Box(
                        Modifier.size(24.dp).clip(CircleShape).background(MaterialTheme.colorScheme.error),
                        contentAlignment = Alignment.Center,
                    ) {
                        Icon(Icons.Filled.Close, contentDescription = null, modifier = Modifier.size(16.dp), tint = MaterialTheme.colorScheme.onError)
                    }
                    StepState.ACTIVE -> CircularProgressIndicator(Modifier.size(20.dp), strokeWidth = 2.5.dp)
                    StepState.PENDING -> Box(Modifier.size(10.dp).clip(CircleShape).background(MaterialTheme.colorScheme.outline))
                }
            }
        }
        Text(stringResource(installStepName(step)), style = MaterialTheme.typography.bodyLarge)
    }
}

private fun installStepName(step: InstallStep): Int = when (step) {
    InstallStep.SENDING -> R.string.setup_step_send
    InstallStep.STARTING -> R.string.setup_step_start
    InstallStep.COPYING -> R.string.setup_step_copy
    InstallStep.AUTOLOAD -> R.string.setup_step_autoload
    InstallStep.TILE -> R.string.setup_step_tile
}
