package dev.ps5tools.remote.ui

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
import androidx.compose.animation.togetherWith
import android.provider.Settings
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.interaction.InteractionSource
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.RowScope
import androidx.compose.material3.Button
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.PathMeasure
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.rotate
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.colorResource
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.InstallStep
import java.text.NumberFormat
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.roundToInt
import kotlin.math.sin

object Motion {
    val Ease = CubicBezierEasing(0.2f, 0.8f, 0.2f, 1f)
    const val RISE_MS = 450
    const val STAGGER_MS = 60
    const val PAGE_MS = 380
    const val SUCCESS_HOLD_MS = 1_100L
    const val NAV_MS = 340
    const val PRESS_SCALE = 0.97f
    val Pop = spring<Float>(dampingRatio = 0.62f, stiffness = 700f)
    val Settle = spring<Float>(dampingRatio = Spring.DampingRatioNoBouncy, stiffness = 120f)
}

class RiseMemory {
    private val seen = HashSet<Any>()

    fun first(key: Any): Boolean = seen.add(key)
}

fun Modifier.rise(index: Int = 0, key: Any? = null, memory: RiseMemory? = null): Modifier = composed {
    val progress = remember { Animatable(if (key == null || memory == null || memory.first(key)) 0f else 1f) }
    LaunchedEffect(Unit) {
        if (progress.value < 1f) progress.animateTo(1f, tween(Motion.RISE_MS, delayMillis = index * Motion.STAGGER_MS, easing = Motion.Ease))
    }
    val shift = with(LocalDensity.current) { 24.dp.toPx() }
    graphicsLayer {
        alpha = progress.value
        translationY = (1f - progress.value) * shift
    }
}

@Composable
fun rememberAnimationsOn(): Boolean {
    val resolver = LocalContext.current.contentResolver
    return remember(resolver) {
        Settings.Global.getFloat(resolver, Settings.Global.ANIMATOR_DURATION_SCALE, 1f) > 0f
    }
}

fun Modifier.pressScale(interaction: InteractionSource): Modifier = composed {
    val pressed by interaction.collectIsPressedAsState()
    val scale by animateFloatAsState(if (pressed) Motion.PRESS_SCALE else 1f, Motion.Pop, label = "press")
    graphicsLayer {
        scaleX = scale
        scaleY = scale
    }
}

@Composable
fun PressButton(onClick: () -> Unit, modifier: Modifier = Modifier, enabled: Boolean = true, content: @Composable RowScope.() -> Unit) {
    val interaction = remember { MutableInteractionSource() }
    Button(onClick = onClick, modifier = modifier.pressScale(interaction), enabled = enabled, interactionSource = interaction, content = content)
}

@Composable
fun SwapText(text: String, modifier: Modifier = Modifier, content: @Composable (String) -> Unit) {
    AnimatedContent(
        targetState = text,
        modifier = modifier,
        transitionSpec = {
            (fadeIn(tween(220, delayMillis = 60)) + slideInVertically(tween(260, easing = Motion.Ease)) { it / 3 }) togetherWith
                (fadeOut(tween(140)) + slideOutVertically(tween(200)) { -it / 3 })
        },
        label = "swap",
    ) { content(it) }
}

@Composable
fun ScanRadar(active: Boolean, found: List<String>, modifier: Modifier = Modifier) {
    val tint = MaterialTheme.colorScheme.primary
    val hub = colorResource(R.color.launcher_background)
    val blip = MaterialTheme.colorScheme.tertiary
    val motion = rememberAnimationsOn()
    val loop = rememberInfiniteTransition(label = "radar")
    val pulseAnim = loop.animateFloat(0f, 1f, infiniteRepeatable(tween(2_600, easing = LinearEasing)), label = "pulse")
    val sweepAnim = loop.animateFloat(0f, 360f, infiniteRepeatable(tween(3_200, easing = LinearEasing)), label = "sweep")
    val breatheAnim = loop.animateFloat(0.96f, 1.04f, infiniteRepeatable(tween(1_400), RepeatMode.Reverse), label = "breathe")
    val live by animateFloatAsState(if (active) 1f else 0f, tween(600), label = "live")
    BoxWithConstraints(modifier, contentAlignment = Alignment.Center) {
        val side = if (maxWidth < maxHeight) maxWidth else maxHeight
        val radiusPx = with(LocalDensity.current) { side.toPx() } / 2f
        Canvas(Modifier.size(side)) {
            val r = size.minDimension / 2f
            val pulse = if (motion) pulseAnim.value else 0.5f
            val sweep = if (motion) sweepAnim.value else 0f
            for (i in 1..3) {
                drawCircle(tint.copy(alpha = 0.10f), radius = r * i / 3f, style = Stroke(1.dp.toPx()))
            }
            if (live > 0f) {
                for (i in 0..2) {
                    val phase = (pulse + i / 3f) % 1f
                    drawCircle(
                        tint.copy(alpha = (1f - phase) * 0.38f * live),
                        radius = r * (0.22f + 0.78f * phase),
                        style = Stroke(2.dp.toPx()),
                    )
                }
                rotate(sweep) {
                    drawArc(
                        brush = Brush.sweepGradient(0f to Color.Transparent, 0.25f to tint.copy(alpha = 0.34f * live), 0.2501f to Color.Transparent),
                        startAngle = 0f,
                        sweepAngle = 90f,
                        useCenter = true,
                        topLeft = Offset(center.x - r, center.y - r),
                        size = Size(r * 2f, r * 2f),
                    )
                }
            }
        }
        found.forEach { ip ->
            key(ip) {
                val seed = ip.hashCode()
                val angle = ((seed and 0x7fffffff) % 360) * PI / 180.0
                val reach = 0.48f + ((seed ushr 9) and 0xff) / 255f * 0.38f
                val scale = remember { Animatable(0f) }
                LaunchedEffect(Unit) { scale.animateTo(1f, Motion.Pop) }
                Box(
                    Modifier
                        .offset { IntOffset((cos(angle) * radiusPx * reach).roundToInt(), (sin(angle) * radiusPx * reach).roundToInt()) }
                        .graphicsLayer {
                            scaleX = scale.value
                            scaleY = scale.value
                        }
                        .size(16.dp)
                        .clip(CircleShape)
                        .background(blip),
                )
            }
        }
        Box(
            Modifier
                .size(side * 0.3f)
                .graphicsLayer {
                    val breathe = if (motion) breatheAnim.value else 1f
                    val s = 1f + (breathe - 1f) * live
                    scaleX = s
                    scaleY = s
                }
                .clip(CircleShape)
                .background(hub),
            contentAlignment = Alignment.Center,
        ) {
            Image(
                painterResource(R.drawable.ic_launcher_foreground),
                contentDescription = null,
                modifier = Modifier.fillMaxSize().graphicsLayer {
                    scaleX = 1.5f
                    scaleY = 1.5f
                },
            )
        }
    }
}

enum class InstallPhase { RUNNING, DONE, FAILED }

fun installFraction(step: InstallStep?, phase: InstallPhase): Float = when {
    phase != InstallPhase.RUNNING -> 1f
    step == InstallStep.SENDING -> 0.12f
    step == InstallStep.STARTING -> 0.36f
    step == InstallStep.COPYING -> 0.6f
    step == InstallStep.AUTOLOAD -> 0.78f
    step == InstallStep.TILE -> 0.92f
    else -> 0f
}

@Composable
fun InstallRing(step: InstallStep?, phase: InstallPhase, size: Dp, modifier: Modifier = Modifier, label: Boolean = true) {
    val scheme = MaterialTheme.colorScheme
    val color = when (phase) {
        InstallPhase.FAILED -> scheme.error
        else -> scheme.primary
    }
    val track = scheme.surfaceContainerHighest
    val progress by animateFloatAsState(installFraction(step, phase), Motion.Settle, label = "ring")
    val mark by animateFloatAsState(if (phase == InstallPhase.RUNNING) 0f else 1f, tween(460, delayMillis = 120, easing = Motion.Ease), label = "mark")
    val pop by animateFloatAsState(if (phase == InstallPhase.DONE) 1f else 0f, Motion.Pop, label = "pop")
    val motion = rememberAnimationsOn()
    val loop = rememberInfiniteTransition(label = "ring-spin")
    val spinAnim = loop.animateFloat(0f, 360f, infiniteRepeatable(tween(1_400, easing = LinearEasing)), label = "spin")
    val locale = LocalConfiguration.current.locales[0]
    val percentFormat = remember(locale) { NumberFormat.getPercentInstance(locale) }
    Box(modifier.size(size), contentAlignment = Alignment.Center) {
        Canvas(
            Modifier.fillMaxSize().graphicsLayer {
                val s = 1f + 0.06f * pop
                scaleX = s
                scaleY = s
            },
        ) {
            val stroke = this.size.minDimension * 0.07f
            val inset = stroke / 2f
            val arc = Size(this.size.width - stroke, this.size.height - stroke)
            drawArc(track, 0f, 360f, false, Offset(inset, inset), arc, style = Stroke(stroke))
            drawArc(color, -90f, 360f * progress, false, Offset(inset, inset), arc, style = Stroke(stroke, cap = StrokeCap.Round))
            if (phase == InstallPhase.RUNNING && motion) {
                rotate(spinAnim.value) {
                    drawArc(color.copy(alpha = 0.35f), -90f, 42f, false, Offset(inset, inset), arc, style = Stroke(stroke, cap = StrokeCap.Round))
                }
            }
            if (mark > 0f) {
                val w = this.size.width
                val h = this.size.height
                if (phase == InstallPhase.FAILED) {
                    val first = (mark * 2f).coerceIn(0f, 1f)
                    val second = (mark * 2f - 1f).coerceIn(0f, 1f)
                    val a = Offset(w * 0.38f, h * 0.38f)
                    val b = Offset(w * 0.62f, h * 0.38f)
                    drawLine(color, a, Offset(a.x + w * 0.24f * first, a.y + h * 0.24f * first), stroke * 0.9f, StrokeCap.Round)
                    if (second > 0f) {
                        drawLine(color, b, Offset(b.x - w * 0.24f * second, b.y + h * 0.24f * second), stroke * 0.9f, StrokeCap.Round)
                    }
                } else {
                    val path = Path()
                    path.moveTo(w * 0.33f, h * 0.52f)
                    path.lineTo(w * 0.45f, h * 0.64f)
                    path.lineTo(w * 0.68f, h * 0.39f)
                    val measure = PathMeasure()
                    val drawn = Path()
                    measure.setPath(path, false)
                    measure.getSegment(0f, measure.length * mark, drawn, true)
                    drawPath(drawn, color, style = Stroke(stroke * 0.9f, cap = StrokeCap.Round, join = StrokeJoin.Round))
                }
            }
        }
        if (label && phase == InstallPhase.RUNNING) {
            Text(
                percentFormat.format((progress * 100f).roundToInt() / 100.0),
                style = MaterialTheme.typography.headlineMedium,
                color = scheme.onSurface,
                textAlign = TextAlign.Center,
            )
        }
    }
}
