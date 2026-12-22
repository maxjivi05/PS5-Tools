package dev.ps5tools.remote.ui

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.animateContentSize
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.SuggestionChip
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.ripple
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.rotate
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.InstallStep
import dev.ps5tools.remote.data.Jailbreak
import dev.ps5tools.remote.data.LanState
import dev.ps5tools.remote.data.PayloadManager

@OptIn(ExperimentalFoundationApi::class)
@Composable
fun RowCard(
    modifier: Modifier = Modifier,
    onClick: (() -> Unit)? = null,
    onLongClick: (() -> Unit)? = null,
    alpha: () -> Float = { 1f },
    scale: () -> Float = { 1f },
    content: @Composable () -> Unit,
) {
    val shape = MaterialTheme.shapes.large
    val interaction = remember { MutableInteractionSource() }
    val clickable = onClick != null || onLongClick != null
    Surface(
        modifier = modifier
            .fillMaxWidth()
            .padding(horizontal = 16.dp, vertical = 6.dp)
            .pressScale(interaction)
            .graphicsLayer {
                this.alpha = alpha()
                val s = scale()
                scaleX = s
                scaleY = s
            }
            .clip(shape)
            .then(
                if (clickable) {
                    Modifier.combinedClickable(
                        interactionSource = interaction,
                        indication = ripple(),
                        role = Role.Button,
                        onClick = { onClick?.invoke() },
                        onLongClick = onLongClick,
                    )
                } else {
                    Modifier
                },
            ),
        shape = shape,
        color = MaterialTheme.colorScheme.surfaceContainerHigh,
        content = content,
    )
}

fun installStepLabel(step: InstallStep): Int = when (step) {
    InstallStep.SENDING -> R.string.install_step_sending
    InstallStep.STARTING -> R.string.install_step_starting
    InstallStep.COPYING -> R.string.install_step_copying
    InstallStep.AUTOLOAD -> R.string.install_step_autoload
    InstallStep.TILE -> R.string.install_step_tile
}

@Composable
fun networkRowDetail(row: NetworkRow, bundled: String?): String {
    val console = row.console
    val note = row.note
    return when {
        row.step != null -> stringResource(installStepLabel(row.step))
        row.error != null -> stringResource(row.error)
        note != null -> stringResource(note)
        row.done -> stringResource(R.string.install_done)
        console.shownState == LanState.RUNNING -> stringResource(R.string.lan_state_running, console.info?.version.orEmpty())
        console.shownState == LanState.OUTDATED -> stringResource(R.string.lan_state_outdated, console.info?.version.orEmpty(), bundled.orEmpty())
        console.shownState == LanState.LOADER -> stringResource(R.string.lan_state_loader)
        else -> stringResource(R.string.lan_state_no_loader)
    }
}

private enum class RowAction { NONE, INSTALL, UPDATE, OPEN, PROGRESS, WAKE, JAILBREAK }

@Composable
private fun reachColor(reach: Reach): Color {
    val status = LocalStatusColors.current
    return when (reach) {
        Reach.LOCAL -> status.local
        Reach.INTERNET -> status.internet
        Reach.SETUP -> status.setup
        Reach.REST -> status.rest
        Reach.CHECKING, Reach.OFFLINE -> MaterialTheme.colorScheme.outline
    }
}

private fun reachLabel(reach: Reach): Int = when (reach) {
    Reach.LOCAL -> R.string.reach_local
    Reach.INTERNET -> R.string.reach_internet
    Reach.SETUP -> R.string.reach_setup
    Reach.REST -> R.string.reach_rest
    Reach.CHECKING -> R.string.reach_checking
    Reach.OFFLINE -> R.string.offline
}

@Composable
fun NetworkConsoleRow(entry: HomeEntry, bundled: String?, modifier: Modifier, onInstall: () -> Unit, onOpen: () -> Unit, onJailbreak: () -> Unit, onLink: (String) -> Unit) {
    ConsoleCard(entry, bundled, modifier, onOpen = onOpen, onInstall = onInstall, onJailbreak = onJailbreak, onLink = onLink)
}

@Composable
fun ConsoleCard(
    entry: HomeEntry,
    bundled: String?,
    modifier: Modifier,
    opening: Boolean = false,
    onOpen: () -> Unit,
    onInstall: () -> Unit = {},
    onLongPress: (() -> Unit)? = null,
    onWake: (() -> Unit)? = null,
    onJailbreak: () -> Unit = {},
    onLink: (String) -> Unit,
    optionsButton: Boolean = false,
) {
    val row = entry.row
    val console = row?.console
    val failed = row?.error != null && row.step == null
    val asleep = console?.asleep == true
    val action = when {
        entry.jailbreak == Jailbreak.READY || (entry.jailbreak != Jailbreak.NONE && (!asleep || onWake == null)) -> RowAction.JAILBREAK
        (row == null || asleep) && onWake != null && (entry.reach == Reach.REST || entry.reach == Reach.OFFLINE) -> RowAction.WAKE
        row == null -> if (entry.reach == Reach.OFFLINE || entry.reach == Reach.REST || entry.reach == Reach.CHECKING) RowAction.NONE else RowAction.OPEN
        row.busy || row.done -> RowAction.PROGRESS
        console?.shownState == LanState.OUTDATED -> RowAction.UPDATE
        console?.shownState == LanState.LOADER -> RowAction.INSTALL
        console?.shownState == LanState.RUNNING -> RowAction.OPEN
        else -> RowAction.NONE
    }
    val detail = when {
        row != null && asleep -> row.console.ip
        row != null -> networkRowDetail(row, bundled).let { if (console != null && console.label != console.ip) stringResource(R.string.peer_line, console.ip, it) else it }
        entry.reach == Reach.INTERNET -> entry.saved?.tailnetIp ?: entry.probe?.ip.orEmpty()
        else -> listOfNotNull(entry.saved?.lanIp, entry.saved?.tailnetIp).joinToString(" · ")
    }
    val haptics = LocalHapticFeedback.current
    val install = {
        haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
        onInstall()
    }
    val dim by animateFloatAsState(if (entry.reach == Reach.OFFLINE && action != RowAction.WAKE) 0.6f else 1f, tween(320), label = "dim")
    val lift by animateFloatAsState(if (opening) 1f else 0f, Motion.Pop, label = "lift")
    val tap = when (action) {
        RowAction.OPEN -> onOpen
        RowAction.INSTALL, RowAction.UPDATE -> install
        RowAction.WAKE -> onWake
        RowAction.JAILBREAK -> onJailbreak
        else -> null
    }
    RowCard(
        modifier = modifier,
        onClick = tap,
        onLongClick = onLongPress?.let { lp ->
            {
                haptics.performHapticFeedback(HapticFeedbackType.LongPress)
                lp()
            }
        },
        alpha = { dim },
        scale = { 1f + 0.015f * lift },
    ) {
        Column(Modifier.animateContentSize(spring(dampingRatio = 0.86f, stiffness = 380f))) {
            Row(
                Modifier.padding(start = 16.dp, end = 12.dp, top = 14.dp, bottom = 14.dp).heightIn(min = 52.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(14.dp),
            ) {
                ReachBadge(entry.reach, opening || entry.reach == Reach.CHECKING)
                Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(2.dp)) {
                    Text(entry.name, style = MaterialTheme.typography.titleMedium, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    SwapText(if (opening) stringResource(R.string.state_connecting) else stringResource(reachLabel(entry.reach))) {
                        Text(it, style = MaterialTheme.typography.labelMedium, color = reachColor(entry.reach))
                    }
                    if (detail.isNotEmpty()) {
                        SwapText(detail) {
                            Text(
                                it,
                                style = MaterialTheme.typography.bodySmall,
                                color = if (failed) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.onSurfaceVariant,
                                maxLines = 2,
                                overflow = TextOverflow.Ellipsis,
                            )
                        }
                    }
                    console?.pldmgr?.let { version ->
                        SuggestionChip(
                            onClick = { onLink(PayloadManager.url(console.ip)) },
                            label = { Text(stringResource(R.string.lan_pldmgr, version)) },
                        )
                    }
                }
                AnimatedContent(
                    targetState = action,
                    transitionSpec = {
                        (fadeIn(tween(220, delayMillis = 80)) + scaleIn(Motion.Pop, initialScale = 0.8f)) togetherWith
                            (fadeOut(tween(120)) + scaleOut(tween(160), targetScale = 0.8f))
                    },
                    contentAlignment = Alignment.CenterEnd,
                    label = "row-action",
                ) { shown ->
                    Box(Modifier.widthIn(min = 40.dp), contentAlignment = Alignment.CenterEnd) {
                        when (shown) {
                            RowAction.PROGRESS -> InstallRing(row?.step, row?.phase ?: InstallPhase.RUNNING, 40.dp, Modifier.padding(end = 8.dp), label = false)
                            RowAction.OPEN -> {
                                val nudge by animateFloatAsState(if (opening) 1f else 0f, Motion.Pop, label = "nudge")
                                Icon(
                                    Icons.AutoMirrored.Filled.KeyboardArrowRight,
                                    contentDescription = stringResource(R.string.lan_open),
                                    tint = MaterialTheme.colorScheme.onSurfaceVariant,
                                    modifier = Modifier.padding(end = 4.dp).graphicsLayer { translationX = nudge * 8.dp.toPx() },
                                )
                            }
                            RowAction.UPDATE -> PressButton(onClick = install) { Text(stringResource(R.string.lan_update)) }
                            RowAction.INSTALL -> PressButton(onClick = install) { Text(stringResource(R.string.lan_install)) }
                            RowAction.JAILBREAK -> PressButton(onClick = onJailbreak) { Text(stringResource(R.string.jailbreak)) }
                            RowAction.WAKE -> FilledTonalButton(onClick = { onWake?.invoke() }) {
                                Icon(painterResource(R.drawable.ic_power), contentDescription = null, modifier = Modifier.size(18.dp))
                                Spacer(Modifier.width(6.dp))
                                Text(stringResource(R.string.wake))
                            }
                            RowAction.NONE -> {}
                        }
                    }
                }
                if (optionsButton && onLongPress != null) {
                    IconButton(onClick = onLongPress) {
                        Icon(Icons.Filled.MoreVert, contentDescription = stringResource(R.string.menu_more), tint = MaterialTheme.colorScheme.onSurfaceVariant)
                    }
                }
            }
            AnimatedVisibility(
                visible = row?.busy == true,
                enter = expandVertically(tween(260, easing = Motion.Ease)) + fadeIn(tween(200)),
                exit = shrinkVertically(tween(220)) + fadeOut(tween(160)),
            ) {
                val progress by animateFloatAsState(installFraction(row?.step, row?.phase ?: InstallPhase.RUNNING), Motion.Settle, label = "row-progress")
                LinearProgressIndicator(
                    progress = { progress },
                    modifier = Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, bottom = 16.dp).clip(CircleShape),
                )
            }
        }
    }
}

@Composable
private fun ReachBadge(reach: Reach, opening: Boolean) {
    val color by animateColorAsState(reachColor(reach), tween(400), label = "reach")
    val ring by animateFloatAsState(if (opening) 1f else 0f, tween(260, easing = Motion.Ease), label = "ring")
    val live = reach == Reach.LOCAL || reach == Reach.INTERNET || reach == Reach.REST
    val motion = rememberAnimationsOn() && (live || opening || ring > 0f)
    val loop = if (motion) rememberInfiniteTransition(label = "badge") else null
    val pulse = loop?.animateFloat(0f, 1f, infiniteRepeatable(tween(2_200, easing = LinearEasing)), label = "pulse")
    val spin = loop?.animateFloat(0f, 360f, infiniteRepeatable(tween(900, easing = LinearEasing)), label = "spin")
    val container = MaterialTheme.colorScheme.surfaceContainerHighest
    Box(Modifier.size(44.dp), contentAlignment = Alignment.Center) {
        Canvas(Modifier.fillMaxSize()) {
            val r = size.minDimension / 2f
            if (live && pulse != null && ring < 1f) {
                val p = pulse.value
                drawCircle(color.copy(alpha = 0.28f * (1f - p) * (1f - ring)), r * (0.7f + 0.3f * p))
            }
            drawCircle(container, r * 0.78f)
            drawCircle(color.copy(alpha = 0.18f), r * 0.78f)
            if (ring > 0f) {
                val stroke = 3.dp.toPx()
                val inset = stroke / 2f
                rotate(spin?.value ?: 0f) {
                    drawArc(
                        color.copy(alpha = ring),
                        -90f,
                        250f * ring,
                        false,
                        Offset(inset, inset),
                        Size(size.width - stroke, size.height - stroke),
                        style = Stroke(stroke, cap = StrokeCap.Round),
                    )
                }
            }
        }
        Icon(
            painterResource(R.drawable.ic_notification),
            contentDescription = null,
            tint = color,
            modifier = Modifier.size(20.dp),
        )
    }
}
