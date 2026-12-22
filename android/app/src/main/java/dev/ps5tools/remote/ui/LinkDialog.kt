package dev.ps5tools.remote.ui

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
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
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.painter.Painter
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import dev.ps5tools.remote.R

private fun stageLabel(stage: LinkStage): Int = when (stage) {
    LinkStage.PAIRING -> R.string.link_pairing
    LinkStage.PAIRED -> R.string.link_paired
    LinkStage.WAKING -> R.string.link_waking
    LinkStage.CONNECTING -> R.string.state_connecting
    LinkStage.CONNECTED -> R.string.state_running
    LinkStage.FAILED -> R.string.link_failed
    LinkStage.NOTE, LinkStage.CONFIRM -> R.string.jailbreak
    LinkStage.RESTING -> R.string.jailbreak_resting
    LinkStage.FINDING -> R.string.jailbreak_finding
    LinkStage.STARTING -> R.string.jailbreak_starting
    LinkStage.JAILBREAKING -> R.string.jailbreak_running
}

@Composable
fun LinkHost(link: LinkState?, onDismiss: () -> Unit, onConfirm: () -> Unit = {}) {
    var shown by remember { mutableStateOf(link) }
    var visible by remember { mutableStateOf(false) }
    LaunchedEffect(link) {
        if (link != null) {
            shown = link
            visible = true
        } else {
            visible = false
        }
    }
    shown?.let { state -> LinkDialog(state, visible, onGone = { if (!visible) shown = null }, onDismiss = onDismiss, onConfirm = onConfirm) }
}

@Composable
private fun LinkDialog(state: LinkState, visible: Boolean, onGone: () -> Unit, onDismiss: () -> Unit, onConfirm: () -> Unit) {
    val settled = state.stage == LinkStage.FAILED || state.stage == LinkStage.NOTE
    val haptics = LocalHapticFeedback.current
    LaunchedEffect(state.stage) {
        when (state.stage) {
            LinkStage.PAIRED, LinkStage.CONNECTED -> haptics.performHapticFeedback(HapticFeedbackType.LongPress)
            LinkStage.FAILED -> haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
            else -> {}
        }
    }
    Dialog(
        onDismissRequest = { if (settled) onDismiss() },
        properties = DialogProperties(dismissOnBackPress = settled, dismissOnClickOutside = settled),
    ) {
        val enter = remember { Animatable(0f) }
        LaunchedEffect(visible) {
            if (visible) {
                enter.animateTo(1f, Motion.Pop)
            } else {
                enter.animateTo(0f, tween(220, easing = Motion.Ease))
                onGone()
            }
        }
        Surface(
            shape = MaterialTheme.shapes.extraLarge,
            color = MaterialTheme.colorScheme.surfaceContainerHigh,
            modifier = Modifier.graphicsLayer {
                val s = 0.9f + 0.1f * enter.value
                scaleX = s
                scaleY = s
                alpha = enter.value.coerceIn(0f, 1f)
            },
        ) {
            Column(
                Modifier.padding(horizontal = 24.dp, vertical = 24.dp).fillMaxWidth(),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.spacedBy(14.dp),
            ) {
                LinkAnimation(state.stage, Modifier.fillMaxWidth().height(96.dp))
                Text(state.name, style = MaterialTheme.typography.titleLarge, textAlign = TextAlign.Center)
                SwapText(stringResource(stageLabel(state.stage))) {
                    Text(
                        it,
                        style = MaterialTheme.typography.titleSmall,
                        color = when (state.stage) {
                            LinkStage.FAILED -> MaterialTheme.colorScheme.error
                            LinkStage.PAIRED, LinkStage.CONNECTED -> LocalStatusColors.current.local
                            else -> MaterialTheme.colorScheme.primary
                        },
                    )
                }
                AnimatedVisibility(visible = state.message != null, enter = fadeIn() + expandVertically(), exit = fadeOut() + shrinkVertically()) {
                    state.message?.let {
                        Text(
                            stringResource(it),
                            style = MaterialTheme.typography.bodyMedium,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                            textAlign = TextAlign.Center,
                        )
                    }
                }
                AnimatedVisibility(visible = settled || state.cancellable, enter = fadeIn(), exit = fadeOut()) {
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        TextButton(onClick = onDismiss) { Text(stringResource(if (settled) R.string.close else R.string.cancel)) }
                        if (state.stage == LinkStage.CONFIRM) PressButton(onClick = onConfirm) { Text(stringResource(R.string.jailbreak_continue)) }
                    }
                }
            }
        }
    }
}

@Composable
fun LinkAnimation(stage: LinkStage, modifier: Modifier = Modifier) {
    val scheme = MaterialTheme.colorScheme
    val done = stage == LinkStage.PAIRED || stage == LinkStage.CONNECTED
    val failed = stage == LinkStage.FAILED
    val accent by animateColorAsState(
        when {
            failed -> scheme.error
            done -> LocalStatusColors.current.local
            else -> scheme.primary
        },
        tween(400),
        label = "link-accent",
    )
    val motion = rememberAnimationsOn()
    val loop = rememberInfiniteTransition(label = "link")
    val flow = loop.animateFloat(0f, 1f, infiniteRepeatable(tween(1_300, easing = LinearEasing)), label = "flow")
    val breathe = loop.animateFloat(0f, 1f, infiniteRepeatable(tween(1_600, easing = LinearEasing), RepeatMode.Restart), label = "breathe")
    val fill by animateFloatAsState(if (done) 1f else 0f, tween(520, easing = Motion.Ease), label = "fill")
    var popTarget by remember { mutableStateOf(0f) }
    LaunchedEffect(done, failed) { popTarget = if (done || failed) 1f else 0f }
    val pop by animateFloatAsState(popTarget, Motion.Pop, label = "pop")
    val track = scheme.surfaceContainerHighest
    val waking = stage == LinkStage.WAKING || stage == LinkStage.JAILBREAKING
    val streaming = !done && !failed && stage != LinkStage.NOTE && stage != LinkStage.CONFIRM
    Row(modifier, verticalAlignment = Alignment.CenterVertically) {
        LinkNode(painterResource(R.drawable.ic_phone), accent, track, glow = 0f, active = done)
        Box(Modifier.weight(1f).fillMaxSize(), contentAlignment = Alignment.Center) {
            Canvas(Modifier.fillMaxSize()) {
                val y = size.height / 2f
                val pad = 6.dp.toPx()
                val x0 = pad
                val x1 = size.width - pad
                val stroke = 3.dp.toPx()
                drawLine(
                    if (failed) accent.copy(alpha = 0.5f) else track,
                    Offset(x0, y),
                    Offset(x1, y),
                    stroke,
                    StrokeCap.Round,
                    PathEffect.dashPathEffect(floatArrayOf(6.dp.toPx(), 6.dp.toPx())),
                )
                if (fill > 0f) drawLine(accent, Offset(x0, y), Offset(x0 + (x1 - x0) * fill, y), stroke, StrokeCap.Round)
                if (streaming && motion) {
                    for (i in 0 until 3) {
                        var p = (flow.value + i / 3f) % 1f
                        if (stage == LinkStage.PAIRING && i == 1) p = 1f - p
                        val a = when {
                            p < 0.15f -> p / 0.15f
                            p > 0.85f -> (1f - p) / 0.15f
                            else -> 1f
                        }
                        drawCircle(accent.copy(alpha = a), 4.5.dp.toPx(), Offset(x0 + (x1 - x0) * p, y))
                    }
                }
                if (pop > 0.01f) {
                    val r = 15.dp.toPx() * pop
                    val c = Offset(size.width / 2f, y)
                    drawCircle(accent, r, c)
                    val w = 2.5.dp.toPx() * pop
                    if (failed) {
                        val k = r * 0.38f
                        drawLine(Color.White, Offset(c.x - k, c.y - k), Offset(c.x + k, c.y + k), w, StrokeCap.Round)
                        drawLine(Color.White, Offset(c.x + k, c.y - k), Offset(c.x - k, c.y + k), w, StrokeCap.Round)
                    } else {
                        val path = Path().apply {
                            moveTo(c.x - r * 0.42f, c.y + r * 0.02f)
                            lineTo(c.x - r * 0.1f, c.y + r * 0.34f)
                            lineTo(c.x + r * 0.44f, c.y - r * 0.3f)
                        }
                        drawPath(path, Color.White, style = Stroke(w, cap = StrokeCap.Round))
                    }
                }
            }
        }
        LinkNode(painterResource(R.drawable.ic_notification), accent, track, glow = if (waking && motion) breathe.value else 0f, active = done || waking)
    }
}

@Composable
private fun LinkNode(icon: Painter, accent: Color, track: Color, glow: Float, active: Boolean) {
    val tint by animateColorAsState(if (active) accent else MaterialTheme.colorScheme.onSurfaceVariant, tween(400), label = "node-tint")
    Box(Modifier.size(64.dp), contentAlignment = Alignment.Center) {
        Canvas(Modifier.fillMaxSize()) {
            val r = size.minDimension / 2f
            if (glow > 0f) {
                drawCircle(accent.copy(alpha = 0.35f * (1f - glow)), r * (0.72f + 0.28f * glow))
                drawCircle(accent.copy(alpha = 0.2f * (1f - ((glow + 0.5f) % 1f))), r * (0.72f + 0.28f * ((glow + 0.5f) % 1f)))
            }
            drawCircle(track, r * 0.72f)
            drawCircle(tint.copy(alpha = 0.16f), r * 0.72f)
        }
        Icon(icon, contentDescription = null, tint = tint, modifier = Modifier.size(26.dp))
    }
}
