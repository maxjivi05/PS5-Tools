package dev.ps5tools.remote

import android.Manifest
import android.graphics.Color
import android.content.pm.PackageManager
import android.os.Build
import android.content.Intent
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.ui.platform.LocalContext
import androidx.core.content.ContextCompat
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.ViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import androidx.lifecycle.viewmodel.compose.viewModel
import androidx.lifecycle.viewmodel.initializer
import androidx.lifecycle.viewmodel.viewModelFactory
import androidx.navigation.NavBackStackEntry
import androidx.navigation.NavHostController
import androidx.navigation.NavType
import androidx.navigation.compose.NavHost
import androidx.navigation.compose.composable
import androidx.navigation.compose.rememberNavController
import androidx.navigation.navArgument
import dev.ps5tools.remote.orbit.DownloadNotifier
import dev.ps5tools.remote.ui.AboutScreen
import dev.ps5tools.remote.ui.ConsoleScreen
import dev.ps5tools.remote.ui.ConsoleTab
import dev.ps5tools.remote.ui.ConsoleViewModel
import dev.ps5tools.remote.ui.ConsolesScreen
import dev.ps5tools.remote.ui.ConsolesViewModel
import dev.ps5tools.remote.ui.Motion
import dev.ps5tools.remote.ui.RemoteTheme
import dev.ps5tools.remote.ui.SetupScreen
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import dev.ps5tools.remote.play.GamepadRouter
import dev.ps5tools.remote.ui.PlayScreen
import dev.ps5tools.remote.ui.PlayViewModel
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.launch

class MainActivity : ComponentActivity() {
    private val notificationPermission = registerForActivityResult(ActivityResultContracts.RequestPermission()) {}
    private val openRequests = MutableStateFlow<String?>(null)

    override fun onCreate(savedInstanceState: Bundle?) {
        enableEdgeToEdge()
        super.onCreate(savedInstanceState)
        setContent {
            val dark = isSystemInDarkTheme()
            DisposableEffect(dark) {
                val style = SystemBarStyle.auto(Color.TRANSPARENT, Color.TRANSPARENT) { dark }
                enableEdgeToEdge(statusBarStyle = style, navigationBarStyle = style)
                onDispose {}
            }
            RemoteTheme {
                AppNavigation(onRemoteAccess = ::onRemoteAccess, openRequests = openRequests, onOpened = { openRequests.value = null })
            }
        }
        takeOpenRequest(intent)
        lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) {
                app().notificationAsks.collect { askForNotifications() }
            }
        }
    }

    @android.annotation.SuppressLint("RestrictedApi")
    override fun dispatchKeyEvent(event: android.view.KeyEvent): Boolean =
        GamepadRouter.dispatch(event) || super.dispatchKeyEvent(event)

    @android.annotation.SuppressLint("RestrictedApi")
    override fun dispatchGenericMotionEvent(ev: android.view.MotionEvent): Boolean =
        GamepadRouter.dispatch(ev) || super.dispatchGenericMotionEvent(ev)

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        takeOpenRequest(intent)
    }

    private fun takeOpenRequest(intent: Intent?) {
        intent?.getStringExtra(DownloadNotifier.EXTRA_CONSOLE)?.let { openRequests.value = it }
        intent?.removeExtra(DownloadNotifier.EXTRA_CONSOLE)
    }

    private fun askForNotifications() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU &&
            ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
        ) {
            notificationPermission.launch(Manifest.permission.POST_NOTIFICATIONS)
        }
    }

    private fun onRemoteAccess(on: Boolean) {
        if (on) askForNotifications()
        app().setRemoteAccess(on)
    }
}

@Composable
private inline fun <reified VM : ViewModel> appViewModel(key: String? = null, crossinline create: (App) -> VM): VM {
    val app = LocalContext.current.app()
    return viewModel(key = key, factory = viewModelFactory { initializer { create(app) } })
}

@Composable
private fun AppNavigation(onRemoteAccess: (Boolean) -> Unit, openRequests: StateFlow<String?>, onOpened: () -> Unit) {
    val nav = rememberNavController()
    val consolesVm = appViewModel { ConsolesViewModel(it) }
    val onboarded by consolesVm.onboarded.collectAsStateWithLifecycle()
    var start by rememberSaveable { mutableStateOf<String?>(null) }
    LaunchedEffect(onboarded) {
        if (start == null) start = when (onboarded) {
            null -> null
            true -> "consoles"
            false -> "setup"
        }
    }
    val startRoute = start
    if (startRoute == null) {
        Surface(Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.surface) {}
        return
    }
    val request by openRequests.collectAsStateWithLifecycle()
    LaunchedEffect(request) {
        val id = request ?: return@LaunchedEffect
        nav.navigate("console/$id?tab=$TAB_ORBIT") {
            popUpTo("consoles")
            launchSingleTop = true
        }
        onOpened()
    }
    NavHost(
        navController = nav,
        startDestination = startRoute,
        enterTransition = { slideInHorizontally(tween(Motion.NAV_MS, easing = Motion.Ease)) { it / 10 } + fadeIn(tween(Motion.NAV_MS / 2, delayMillis = Motion.NAV_MS / 6)) },
        exitTransition = { slideOutHorizontally(tween(Motion.NAV_MS, easing = Motion.Ease)) { -it / 10 } + fadeOut(tween(Motion.NAV_MS / 3)) },
        popEnterTransition = { slideInHorizontally(tween(Motion.NAV_MS, easing = Motion.Ease)) { -it / 10 } + fadeIn(tween(Motion.NAV_MS / 2, delayMillis = Motion.NAV_MS / 6)) },
        popExitTransition = { slideOutHorizontally(tween(Motion.NAV_MS, easing = Motion.Ease)) { it / 10 } + fadeOut(tween(Motion.NAV_MS / 3)) },
    ) {
        composable("setup") {
            SetupScreen(
                vm = consolesVm,
                onFinish = { id ->
                    nav.navigate("consoles") {
                        popUpTo(nav.graph.id) { inclusive = true }
                        launchSingleTop = true
                    }
                    if (id != null) nav.navigate("console/$id") { launchSingleTop = true }
                },
            )
        }
        composable("consoles") {
            ConsolesScreen(
                vm = consolesVm,
                onOpen = { id -> nav.navigate("console/$id") { launchSingleTop = true } },
                onPlay = { id -> nav.navigate("play/$id") { launchSingleTop = true } },
                onAbout = { nav.navigate("about") { launchSingleTop = true } },
                onSetup = { nav.navigate("setup") { launchSingleTop = true } },
                onRemoteAccess = onRemoteAccess,
            )
        }
        composable(
            "console/{id}?tab={tab}",
            arguments = listOf(navArgument("tab") { type = NavType.StringType; defaultValue = "" }),
        ) { entry ->
            val id = entry.arguments?.getString("id").orEmpty()
            val tab = if (entry.arguments?.getString("tab") == TAB_ORBIT) ConsoleTab.ORBIT else ConsoleTab.PS5TOOLS
            val vm = appViewModel(key = "console-$id") { ConsoleViewModel(it, id, tab) }
            ConsoleScreen(vm = vm, onBack = { nav.popFrom(entry) }, onPlay = { nav.navigate("play/$it") { launchSingleTop = true } })
        }
        composable("play/{id}") { entry ->
            val id = entry.arguments?.getString("id").orEmpty()
            val vm = appViewModel(key = "play-$id") { PlayViewModel(it, id) }
            PlayScreen(vm = vm, onBack = { nav.popFrom(entry) })
        }
        composable("about") { entry ->
            AboutScreen(onBack = { nav.popFrom(entry) })
        }
    }
}

private fun NavHostController.popFrom(entry: NavBackStackEntry) {
    if (entry.lifecycle.currentState == Lifecycle.State.RESUMED) popBackStack()
}

private const val TAB_ORBIT = "orbit"
