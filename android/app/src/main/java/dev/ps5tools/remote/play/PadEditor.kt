package dev.ps5tools.remote.play

import android.graphics.Paint
import android.graphics.RectF
import androidx.compose.foundation.background
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.IconButton
import androidx.compose.material3.Icon
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.DropdownMenu
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material.icons.Icons
import androidx.compose.foundation.verticalScroll
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChange
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.LosslessState
import dev.ps5tools.remote.ui.LosslessProgress
import dev.ps5tools.remote.ui.label
import kotlin.math.abs
import kotlin.math.max

data class FrameGenChoice(val target: Int, val targets: List<Int>, val lossless: LosslessState)

@Composable
fun PadEditor(
    config: PadConfig,
    onChange: (PadConfig) -> Unit,
    onDone: () -> Unit,
    modifier: Modifier = Modifier,
    frameGen: FrameGenChoice? = null,
    onFrameGen: (Int) -> Unit = {},
    onImport: () -> Unit = {},
) {
    val density = LocalDensity.current.density
    val art = remember(density) { PadArt(density) }
    val live = remember { PadLive() }
    val latest by rememberUpdatedState(config)
    val save by rememberUpdatedState(onChange)
    var selected by remember { mutableStateOf<PadPart?>(null) }
    var airOptions by remember { mutableStateOf(false) }
    var drag by remember { mutableStateOf<Pair<PadPart, RectF>?>(null) }
    var frame by remember { mutableIntStateOf(0) }
    val outline = remember(density) { Paint(Paint.ANTI_ALIAS_FLAG).apply { color = 0xFF1A9FFF.toInt(); strokeWidth = 2f * density } }
    val handle = 14f * density
    val minSize = 28f * density
    BoxWithConstraints(modifier.fillMaxSize().background(Color(0xCC0A0B0D))) {
        val geometry = rememberPadGeometry(constraints.maxWidth.toFloat(), constraints.maxHeight.toFloat())
        val w = constraints.maxWidth.toFloat()
        val h = constraints.maxHeight.toFloat()
        val rects = remember(geometry, config) { geometry.resolve(config) }
        val current by rememberUpdatedState(rects)
        androidx.compose.foundation.Canvas(
            Modifier.fillMaxSize().pointerInput(geometry) {
                awaitEachGesture {
                    val down = awaitFirstDown()
                    val p = down.position
                    val r = current
                    val sel = selected?.let { part -> r[part]?.let { part to it } }
                    val corner = sel?.second?.let { rect ->
                        val hx = if (abs(p.x - rect.left) < handle) 1 else if (abs(p.x - rect.right) < handle) 2 else 0
                        val vy = if (abs(p.y - rect.top) < handle) 4 else if (abs(p.y - rect.bottom) < handle) 8 else 0
                        if (hx != 0 && vy != 0) hx or vy else 0
                    } ?: 0
                    val part = if (corner != 0) sel?.first else r.entries.lastOrNull { it.value.contains(p.x, p.y) }?.key
                    selected = part
                    frame++
                    val start = part?.let { r[it] } ?: return@awaitEachGesture
                    var moved = 0f
                    while (true) {
                        val event = awaitPointerEvent()
                        val change = event.changes.firstOrNull { it.id == down.id } ?: break
                        if (!change.pressed) break
                        moved += change.positionChange().let { abs(it.x) + abs(it.y) }
                        change.consume()
                        if (moved < viewConfiguration.touchSlop) continue
                        val dx = change.position.x - p.x
                        val dy = change.position.y - p.y
                        val next = if (corner == 0) moveBy(start, dx, dy, w, h) else resize(start, corner, dx, dy, part.round, minSize, w, h)
                        drag = part to next
                        frame++
                    }
                    drag?.let { (dragged, rect) -> save(latest.with(dragged, geometry.store(rect))) }
                    drag = null
                    frame++
                }
            },
        ) {
            frame.let { }
            val shown = drag?.let { (part, rect) -> rects + (part to rect) } ?: rects
            val canvas = drawContext.canvas.nativeCanvas
            drawPad(canvas, art, shown, config.sticks, live, density, editing = true)
            selected?.let { shown[it] }?.let { r ->
                outline.style = Paint.Style.STROKE
                canvas.drawRect(r, outline)
                outline.style = Paint.Style.FILL
                for (x in listOf(r.left, r.right)) for (y in listOf(r.top, r.bottom)) canvas.drawCircle(x, y, handle / 2.5f, outline)
            }
        }
        Column(
            Modifier.align(Alignment.Center)
                .background(Color(0xE6121418), RoundedCornerShape(20.dp)).padding(horizontal = 14.dp, vertical = 8.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            if (airOptions && config.airTriggers) {
                AirOptions(config, onChange = { save(it) }, onBack = { airOptions = false })
                return@Column
            }
            SingleChoiceSegmentedButtonRow {
                val modes = listOf(StickMode.FIXED to R.string.pad_sticks_fixed, StickMode.ADAPTIVE to R.string.pad_sticks_adaptive, StickMode.HIDDEN to R.string.pad_sticks_hidden)
                modes.forEachIndexed { i, (mode, label) ->
                    SegmentedButton(
                        selected = config.sticks == mode,
                        onClick = { save(latest.copy(sticks = mode)) },
                        shape = SegmentedButtonDefaults.itemShape(i, modes.size),
                        icon = {},
                    ) { Text(stringResource(label), style = MaterialTheme.typography.labelMedium) }
                }
            }
            if (frameGen != null) {
                val lossless = frameGen.lossless
                Row(horizontalArrangement = Arrangement.spacedBy(10.dp), verticalAlignment = Alignment.CenterVertically) {
                    AirLabel(stringResource(R.string.play_frame_gen))
                    TextChoice(
                        listOf(0 to stringResource(R.string.node_state_off)) + frameGen.targets.map { it to it.toString() },
                        frameGen.target, enabled = lossless.ready, onPick = onFrameGen,
                    )
                }
                if (lossless.progress != null) LosslessProgress(lossless.progress)
                else if (lossless.models != null && !lossless.ready) {
                    lossless.problem?.let { AirLabel(stringResource(it.label)) }
                    TextButton(onClick = onImport) { Text(stringResource(R.string.lossless_needed)) }
                }
            }
            Row(horizontalArrangement = Arrangement.spacedBy(10.dp), verticalAlignment = Alignment.CenterVertically) {
                Text(stringResource(R.string.pad_air_triggers), color = Color.White, style = MaterialTheme.typography.labelLarge)
                Switch(config.airTriggers, { save(latest.copy(airTriggers = it)) })
                IconButton(onClick = { airOptions = true }, enabled = config.airTriggers) {
                    Icon(Icons.Filled.Settings, stringResource(R.string.pad_air_triggers), tint = if (config.airTriggers) Color.White else Color.Gray)
                }
                TextButton(onClick = { selected = null; save(latest.resetLayout()) }) { Text(stringResource(R.string.pad_reset)) }
                FilledTonalButton(onClick = onDone) { Text(stringResource(R.string.pad_done)) }
            }
        }
    }
}

@Composable
private fun AirOptions(config: PadConfig, onChange: (PadConfig) -> Unit, onBack: () -> Unit) {
    val latest by rememberUpdatedState(config)
    Column(
        Modifier.heightIn(max = 300.dp).width(IntrinsicSize.Max).verticalScroll(rememberScrollState()),
        verticalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        AirSwitch(stringResource(R.string.pad_air_vibration), config.airVibration) { onChange(latest.copy(airVibration = it)) }
        AirSwitch(stringResource(R.string.pad_air_screen_light), config.airScreenLight) { onChange(latest.copy(airScreenLight = it)) }
        AirLabel(stringResource(R.string.pad_air_led))
        AirChoice(listOf(AirLed.OFF to R.string.pad_air_led_off, AirLed.STEADY to R.string.pad_air_led_steady, AirLed.PULSE to R.string.pad_air_led_pulse), config.airLed) {
            onChange(latest.copy(airLed = it))
        }
        for (trigger in AirTrigger.entries) {
            val setup = config.air(trigger)
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                AirLabel(stringResource(if (trigger == AirTrigger.LEFT) R.string.pad_air_left else R.string.pad_air_right), Modifier.weight(1f))
                AirButtonPicker(setup.button) { onChange(latest.withAir(trigger, latest.air(trigger).copy(button = it))) }
            }
            AirChoice(listOf(AirAction.TAP to R.string.pad_air_tap, AirAction.LATCH to R.string.pad_air_hold, AirAction.RAPID to R.string.pad_air_rapid), setup.action) {
                onChange(latest.withAir(trigger, latest.air(trigger).copy(action = it)))
            }
            if (setup.action == AirAction.RAPID) {
                AirLabel(stringResource(R.string.pad_air_rate))
                AirChoice(listOf(AirRate.LOW to R.string.pad_air_rate_low, AirRate.NORMAL to R.string.pad_air_rate_normal, AirRate.HIGH to R.string.pad_air_rate_high), setup.rate) {
                    onChange(latest.withAir(trigger, latest.air(trigger).copy(rate = it)))
                }
            }
        }
    }
    FilledTonalButton(onClick = onBack) { Text(stringResource(R.string.back)) }
}

@Composable
private fun AirLabel(text: String, modifier: Modifier = Modifier) =
    Text(text, modifier, color = Color.White, style = MaterialTheme.typography.labelLarge)

@Composable
private fun AirSwitch(label: String, on: Boolean, onChange: (Boolean) -> Unit) {
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        AirLabel(label, Modifier.weight(1f))
        Switch(on, onChange)
    }
}

@Composable
private fun <T> AirChoice(options: List<Pair<T, Int>>, value: T, onPick: (T) -> Unit) =
    TextChoice(options.map { (option, label) -> option to stringResource(label) }, value, Modifier.fillMaxWidth(), onPick = onPick)

@Composable
private fun <T> TextChoice(options: List<Pair<T, String>>, value: T, modifier: Modifier = Modifier, enabled: Boolean = true, onPick: (T) -> Unit) {
    SingleChoiceSegmentedButtonRow(modifier) {
        options.forEachIndexed { i, (option, label) ->
            SegmentedButton(
                selected = value == option,
                onClick = { onPick(option) },
                shape = SegmentedButtonDefaults.itemShape(i, options.size),
                icon = {},
                enabled = enabled,
            ) { Text(label, style = MaterialTheme.typography.labelMedium, maxLines = 1) }
        }
    }
}

@Composable
private fun AirButtonPicker(value: PadButton, onPick: (PadButton) -> Unit) {
    var open by remember { mutableStateOf(false) }
    Box {
        OutlinedButton(onClick = { open = true }) { Text(AIR_BUTTONS.getValue(value)) }
        DropdownMenu(open, onDismissRequest = { open = false }) {
            AIR_BUTTONS.forEach { (button, label) ->
                DropdownMenuItem(text = { Text(label) }, onClick = { open = false; onPick(button) })
            }
        }
    }
}

private val AIR_BUTTONS = linkedMapOf(
    PadButton.L2 to "L2", PadButton.R2 to "R2", PadButton.L1 to "L1", PadButton.R1 to "R1",
    PadButton.CROSS to "\u2715", PadButton.CIRCLE to "\u25CB", PadButton.SQUARE to "\u25A1", PadButton.TRIANGLE to "\u25B3",
    PadButton.UP to "\u2191", PadButton.DOWN to "\u2193", PadButton.LEFT to "\u2190", PadButton.RIGHT to "\u2192",
    PadButton.L3 to "L3", PadButton.R3 to "R3",
)

private fun moveBy(r: RectF, dx: Float, dy: Float, w: Float, h: Float): RectF {
    val l = (r.left + dx).coerceIn(0f, max(0f, w - r.width()))
    val t = (r.top + dy).coerceIn(0f, max(0f, h - r.height()))
    return RectF(l, t, l + r.width(), t + r.height())
}

private fun resize(r: RectF, corner: Int, dx: Float, dy: Float, keepAspect: Boolean, minSize: Float, w: Float, h: Float): RectF {
    var l = r.left
    var t = r.top
    var rt = r.right
    var b = r.bottom
    if (corner and 1 != 0) l = (r.left + dx).coerceIn(0f, r.right - minSize)
    if (corner and 2 != 0) rt = (r.right + dx).coerceIn(r.left + minSize, w)
    if (corner and 4 != 0) t = (r.top + dy).coerceIn(0f, r.bottom - minSize)
    if (corner and 8 != 0) b = (r.bottom + dy).coerceIn(r.top + minSize, h)
    if (!keepAspect) return RectF(l, t, rt, b)
    val ax = if (corner and 1 != 0) r.right else r.left
    val ay = if (corner and 4 != 0) r.bottom else r.top
    val limitX = if (corner and 1 != 0) ax else w - ax
    val limitY = if (corner and 4 != 0) ay else h - ay
    val side = max(rt - l, b - t).coerceAtMost(minOf(limitX, limitY)).coerceAtLeast(minSize)
    val nl = if (corner and 1 != 0) ax - side else ax
    val nt = if (corner and 4 != 0) ay - side else ay
    return RectF(nl, nt, nl + side, nt + side)
}
