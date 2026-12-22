package dev.ps5tools.remote.ui

import android.app.Activity
import android.content.pm.ActivityInfo
import android.hardware.input.InputManager
import android.view.Display
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.WindowManager
import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Close
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.IconButtonDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import android.os.Handler
import android.os.Looper
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.displayCutout
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.material3.AlertDialog
import dev.ps5tools.remote.play.PadGeometry
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalWindowInfo
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import dev.ps5tools.remote.R
import dev.ps5tools.remote.play.AirTrigger
import dev.ps5tools.remote.play.AirLed
import dev.ps5tools.remote.play.AirTriggerGlow
import dev.ps5tools.remote.play.AirTriggerInput
import dev.ps5tools.remote.play.DisplayRate
import dev.ps5tools.remote.play.FrameGenChoice
import dev.ps5tools.remote.play.GamepadRouter
import dev.ps5tools.remote.play.HardPad
import dev.ps5tools.remote.play.PadInput
import dev.ps5tools.remote.play.PadEditor
import dev.ps5tools.remote.play.PadOverlay
import dev.ps5tools.remote.play.PadState
import dev.ps5tools.remote.play.RedMagicAirTriggers

@Composable
fun PlayScreen(vm: PlayViewModel, onBack: () -> Unit) {
    val ui by vm.ui.collectAsStateWithLifecycle()
    val pad by vm.pad.collectAsStateWithLifecycle()
    val frameGen by vm.frameGenTarget.collectAsStateWithLifecycle()
    val targets by vm.frameGenTargets.collectAsStateWithLifecycle()
    val lossless by vm.lossless.collectAsStateWithLifecycle()
    val generating by vm.generating.collectAsStateWithLifecycle()
    var screen by remember { mutableStateOf<SurfaceView?>(null) }
    var editing by rememberSaveable { mutableStateOf(false) }
    val air = pad?.airTriggers == true
    val context = LocalContext.current
    var showPad by rememberSaveable { mutableStateOf(true) }
    var airLit by remember { mutableStateOf(emptySet<AirTrigger>()) }
    val running = ui.stage == PlayStage.RUNNING
    FullScreen()
    val activity = context as? Activity
    LaunchedEffect(vm, activity) { if (activity != null) vm.offerFrameGen(DisplayRate.targets(activity)) }
    val pickLossless = rememberLosslessPicker(vm::importLossless)
    if (running && generating > 0) FastScreen(screen, generating)
    var exiting by rememberSaveable { mutableStateOf(false) }
    BackHandler(onBack = { if (editing) editing = false else if (running) exiting = true else onBack() })
    val led = pad?.airLed ?: AirLed.STEADY
    DisposableEffect(air, led) {
        if (air && RedMagicAirTriggers.supported(context)) RedMagicAirTriggers.open(context, led)
        onDispose { if (air) RedMagicAirTriggers.restore(context) }
    }
    val airInput = remember(vm) {
        val handler = Handler(Looper.getMainLooper())
        AirTriggerInput({ r, ms -> handler.postDelayed(r, ms) }, handler::removeCallbacks) { bits -> vm.hard { it.copy(air = bits) } }
    }
    LaunchedEffect(pad) { pad?.let(airInput::configure) }
    DisposableEffect(airInput) { onDispose { airInput.release() } }
    val pads = remember { mutableSetOf<Int>() }
    val letGo = {
        airInput.release()
        airLit = emptySet()
        vm.hard { HardPad() }
        pads.clear()
    }
    val focused = LocalWindowInfo.current.isWindowFocused
    LaunchedEffect(focused) { if (!focused) letGo() }
    DisposableEffect(vm, context) {
        val input = context.getSystemService(InputManager::class.java)
        val listener = object : InputManager.InputDeviceListener {
            override fun onInputDeviceAdded(deviceId: Int) {}
            override fun onInputDeviceChanged(deviceId: Int) {}
            override fun onInputDeviceRemoved(deviceId: Int) {
                if (deviceId in pads) letGo()
            }
        }
        input?.registerInputDeviceListener(listener, Handler(Looper.getMainLooper()))
        onDispose { input?.unregisterInputDeviceListener(listener) }
    }
    DisposableEffect(vm, air, airInput) {
        GamepadRouter.sink = sink@{ e ->
            if (e is KeyEvent) AirTrigger.of(e)?.let { trigger ->
                if (!air) return@sink false
                if (e.repeatCount == 0 && (e.action == KeyEvent.ACTION_DOWN || e.action == KeyEvent.ACTION_UP)) {
                    val down = e.action == KeyEvent.ACTION_DOWN
                    if (airInput.onKey(trigger, down)) {
                        RedMagicAirTriggers.touched(context, trigger, down, pad?.airVibration != false)
                        airLit = if (down) airLit + trigger else airLit - trigger
                    }
                }
                return@sink true
            }
            val used = when (e) {
                is KeyEvent -> vm.hard { PadInput.key(it, e) }
                is MotionEvent -> e.action == MotionEvent.ACTION_MOVE && vm.hard { PadInput.motion(it, e) }
                else -> false
            }
            if (used) {
                showPad = false
                pads += e.deviceId
                vm.gamepad(e.deviceId)
            }
            used
        }
        onDispose {
            GamepadRouter.sink = null
            airLit = emptySet()
        }
    }
    val videoAlpha by animateFloatAsState(if (running) 1f else 0f, tween(450, easing = Motion.Ease), label = "video")
    Box(Modifier.fillMaxSize().background(Color.Black), contentAlignment = Alignment.Center) {
        AndroidView(
            factory = { context ->
                SurfaceView(context).apply {
                    isFocusable = true
                    isFocusableInTouchMode = true
                    holder.addCallback(object : SurfaceHolder.Callback {
                        override fun surfaceCreated(holder: SurfaceHolder) {
                            requestFocus()
                            vm.attach(holder.surface, display?.displayId ?: Display.DEFAULT_DISPLAY)
                        }
                        override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {}
                        override fun surfaceDestroyed(holder: SurfaceHolder) = vm.detach()
                    })
                    screen = this
                }
            },
            modifier = Modifier.aspectRatio(16f / 9f).graphicsLayer { alpha = videoAlpha },
        )
        val config = pad
        AnimatedVisibility(running && showPad && !editing && config != null, enter = fadeIn(tween(300)), exit = fadeOut(tween(200))) {
            if (config != null) PadOverlay(config, onChange = vm::touch, onSettings = { vm.touch(PadState()); editing = true })
        }
        if (running && airLit.isNotEmpty() && pad?.airScreenLight != false) AirTriggerGlow(airLit)
        AnimatedVisibility(running && editing && config != null, enter = fadeIn(tween(200)), exit = fadeOut(tween(200))) {
            if (config != null) {
                PadEditor(
                    config,
                    onChange = vm::savePad,
                    onDone = { editing = false },
                    frameGen = if (vm.frameGenSupported) FrameGenChoice(frameGen, targets, lossless) else null,
                    onFrameGen = vm::setFrameGen,
                    onImport = pickLossless,
                )
            }
        }
        AnimatedVisibility(
            running && !editing, enter = fadeIn(tween(300, delayMillis = 300)), exit = fadeOut(),
            modifier = Modifier.align(Alignment.BottomStart).windowInsetsPadding(WindowInsets.displayCutout).padding(PadGeometry.CHROME_MARGIN_DP.dp),
        ) {
            ChromeButton(painterResource(R.drawable.ic_gamepad), stringResource(R.string.touch_controls), showPad) { showPad = !showPad }
        }
        AnimatedVisibility(
            running && !editing, enter = fadeIn(tween(300, delayMillis = 300)), exit = fadeOut(),
            modifier = Modifier.align(Alignment.BottomEnd).windowInsetsPadding(WindowInsets.displayCutout).padding(PadGeometry.CHROME_MARGIN_DP.dp),
        ) {
            ChromeButton(null, stringResource(R.string.close), false) { exiting = true }
        }
        if (exiting) {
            AlertDialog(
                onDismissRequest = { exiting = false },
                title = { Text(stringResource(R.string.play_exit)) },
                confirmButton = { TextButton(onClick = { exiting = false; onBack() }) { Text(stringResource(R.string.confirm)) } },
                dismissButton = { TextButton(onClick = { exiting = false }) { Text(stringResource(R.string.cancel)) } },
            )
        }
        AnimatedVisibility(!running, enter = fadeIn(tween(250)) + scaleIn(initialScale = 0.94f), exit = fadeOut(tween(350))) {
            Connecting(ui, onRetry = vm::retry, onClose = onBack)
        }
    }
}

@Composable
private fun ChromeButton(icon: androidx.compose.ui.graphics.painter.Painter?, label: String, on: Boolean, onClick: () -> Unit) {
    IconButton(
        onClick = onClick,
        colors = IconButtonDefaults.iconButtonColors(
            containerColor = Color.Black.copy(alpha = if (on) 0.55f else 0.35f),
            contentColor = Color.White.copy(alpha = if (on) 0.95f else 0.7f),
        ),
        modifier = Modifier.size(PadGeometry.CHROME_SIZE_DP.dp),
    ) {
        if (icon != null) Icon(icon, contentDescription = label, modifier = Modifier.size(20.dp))
        else Icon(Icons.Filled.Close, contentDescription = label, modifier = Modifier.size(20.dp))
    }
}

@Composable
private fun Connecting(ui: PlayUi, onRetry: () -> Unit, onClose: () -> Unit) {
    val settled = ui.stage == PlayStage.FAILED || ui.stage == PlayStage.ENDED
    val stage = when (ui.stage) {
        PlayStage.FAILED -> LinkStage.FAILED
        PlayStage.ENDED -> LinkStage.FAILED
        PlayStage.RUNNING -> LinkStage.CONNECTED
        PlayStage.CONNECTING -> LinkStage.CONNECTING
    }
    Column(
        Modifier.width(340.dp).padding(24.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        LinkAnimation(stage, Modifier.width(300.dp).height(96.dp))
        Text(ui.name, style = MaterialTheme.typography.titleLarge, color = Color.White, textAlign = TextAlign.Center)
        SwapText(stringResource(ui.message ?: R.string.state_connecting)) {
            Text(
                it,
                style = MaterialTheme.typography.titleSmall,
                color = if (settled) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.primary,
                textAlign = TextAlign.Center,
            )
        }
        AnimatedVisibility(settled, enter = fadeIn(), exit = fadeOut()) {
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                TextButton(onClick = onClose) { Text(stringResource(R.string.close)) }
                FilledTonalButton(onClick = onRetry) { Text(stringResource(R.string.retry)) }
            }
        }
    }
}

@Composable
private fun FastScreen(screen: SurfaceView?, target: Int) {
    val activity = LocalContext.current as? Activity ?: return
    DisposableEffect(activity, screen, target) {
        DisplayRate.request(activity, screen?.holder?.surface, target)
        onDispose { DisplayRate.release(activity, screen?.holder?.surface) }
    }
}

@Composable
private fun FullScreen() {
    val activity = LocalContext.current as? Activity ?: return
    DisposableEffect(activity) {
        val window = activity.window
        val controller = WindowCompat.getInsetsController(window, window.decorView)
        val orientation = activity.requestedOrientation
        activity.requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        controller.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        controller.hide(WindowInsetsCompat.Type.systemBars())
        onDispose {
            controller.show(WindowInsetsCompat.Type.systemBars())
            window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
            activity.requestedOrientation = orientation
        }
    }
}
