package dev.ps5tools.remote

import android.Manifest
import android.content.ActivityNotFoundException
import android.content.Intent
import android.graphics.Color
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.Settings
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
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.core.content.FileProvider
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.ViewModel
import androidx.lifecycle.compose.LifecycleResumeEffect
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
import androidx.navigation.compose.currentBackStackEntryAsState
import androidx.navigation.compose.rememberNavController
import androidx.navigation.navArgument
import dev.ps5tools.remote.data.AppUpdate
import dev.ps5tools.remote.data.NoticeKind
import dev.ps5tools.remote.notices.Notices
import dev.ps5tools.remote.play.GamepadRouter
import dev.ps5tools.remote.ui.AboutScreen
import dev.ps5tools.remote.ui.AboutSwitch
import dev.ps5tools.remote.ui.AppCredits
import dev.ps5tools.remote.ui.ConsoleScreen
import dev.ps5tools.remote.ui.ConsoleTab
import dev.ps5tools.remote.ui.ConsoleViewModel
import dev.ps5tools.remote.ui.ConsolesScreen
import dev.ps5tools.remote.ui.ConsolesViewModel
import dev.ps5tools.remote.ui.LosslessScreen
import dev.ps5tools.remote.ui.LosslessViewModel
import dev.ps5tools.remote.ui.Motion
import dev.ps5tools.remote.ui.PlayScreen
import dev.ps5tools.remote.ui.PlayViewModel
import dev.ps5tools.remote.ui.RemoteTheme
import dev.ps5tools.remote.ui.SetupScreen
import java.io.File
import kotlinx.coroutines.channels.BufferOverflow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.launch

class MainActivity : ComponentActivity() {
    private var openNoticeSettings = false
    private val notificationPermission = registerForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
        val blocked = openNoticeSettings && !granted && !canExplainNotifications()
        openNoticeSettings = false
        if (blocked) showNoticeSettings()
    }
    private var pendingInstall: File? = null
    private val installPermission = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) {
        val file = pendingInstall
        pendingInstall = null
        if (file != null && canInstall()) launchInstaller(file)
    }
    private val openRequests = MutableStateFlow<OpenRequest?>(null)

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
                AppNavigation(
                    onRemoteAccess = ::onRemoteAccess,
                    openRequests = openRequests,
                    onOpened = { openRequests.value = null },
                    onInstallUpdate = ::installUpdate,
                    onAllowNotices = ::allowNotifications,
                )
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
        intent?.getStringExtra(Notices.EXTRA_CONSOLE)?.let { id ->
            openRequests.value = OpenRequest(id, if (intent.getBooleanExtra(Notices.EXTRA_ORBIT, false)) ConsoleTab.ORBIT else ConsoleTab.PS5TOOLS)
        }
        intent?.removeExtra(Notices.EXTRA_CONSOLE)
    }

    private fun askForNotifications() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU && !Notices.permitted(this)) {
            notificationPermission.launch(Manifest.permission.POST_NOTIFICATIONS)
        }
    }

    private fun allowNotifications() {
        if (Notices.permitted(this)) {
            showNoticeSettings()
        } else {
            openNoticeSettings = !canExplainNotifications()
            askForNotifications()
        }
    }

    private fun canExplainNotifications(): Boolean =
        Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU && shouldShowRequestPermissionRationale(Manifest.permission.POST_NOTIFICATIONS)

    private fun showNoticeSettings() {
        try {
            startActivity(Intent(Settings.ACTION_APP_NOTIFICATION_SETTINGS).putExtra(Settings.EXTRA_APP_PACKAGE, packageName))
        } catch (_: ActivityNotFoundException) {
        }
    }

    private fun installUpdate(update: AppUpdate.Ready) {
        app().updater.later(update.version)
        if (canInstall()) {
            launchInstaller(update.file)
            return
        }
        pendingInstall = update.file
        val settings = Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:$packageName"))
        try {
            installPermission.launch(settings)
        } catch (_: ActivityNotFoundException) {
            pendingInstall = null
        }
    }

    private fun canInstall(): Boolean = Build.VERSION.SDK_INT < Build.VERSION_CODES.O || packageManager.canRequestPackageInstalls()

    private fun launchInstaller(file: File) {
        if (!file.isFile) return
        try {
            val uri = FileProvider.getUriForFile(this, "$packageName.updates", file)
            val view = Intent(Intent.ACTION_VIEW)
                .setDataAndType(uri, "application/vnd.android.package-archive")
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_ACTIVITY_NEW_TASK)
            startActivity(view)
        } catch (_: ActivityNotFoundException) {
        } catch (_: IllegalArgumentException) {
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
private fun AppNavigation(
    onRemoteAccess: (Boolean) -> Unit,
    openRequests: StateFlow<OpenRequest?>,
    onOpened: () -> Unit,
    onInstallUpdate: (AppUpdate.Ready) -> Unit,
    onAllowNotices: () -> Unit,
) {
    val nav = rememberNavController()
    val app = LocalContext.current.app()
    val updater = app.updater
    val consolesVm = appViewModel { ConsolesViewModel(it) }
    val onboarded by consolesVm.home.onboarded.collectAsStateWithLifecycle()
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
    val tabOpens = remember { MutableSharedFlow<OpenRequest>(extraBufferCapacity = 1, onBufferOverflow = BufferOverflow.DROP_OLDEST) }
    LaunchedEffect(request) {
        val open = request ?: return@LaunchedEffect
        nav.navigate("console/${open.console}?tab=${open.tab.id}") {
            popUpTo("consoles")
            launchSingleTop = true
        }
        tabOpens.tryEmit(open)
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
                home = consolesVm.home,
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
            val tab = if (entry.arguments?.getString("tab") == ConsoleTab.ORBIT.id) ConsoleTab.ORBIT else ConsoleTab.PS5TOOLS
            val vm = appViewModel(key = "console-$id") { ConsoleViewModel(it, id, tab) }
            LaunchedEffect(vm) { tabOpens.collect { if (it.console == id) vm.selectTab(it.tab) } }
            ConsoleScreen(vm = vm, onBack = { nav.popFrom(entry) }, onPlay = { nav.navigate("play/$it") { launchSingleTop = true } })
        }
        composable("play/{id}") { entry ->
            val id = entry.arguments?.getString("id").orEmpty()
            val vm = appViewModel(key = "play-$id") { PlayViewModel(it, id) }
            PlayScreen(vm = vm, onBack = { nav.popFrom(entry) })
        }
        composable("about") { entry ->
            val checkUpdates by updater.enabled.collectAsStateWithLifecycle(null)
            val off by app.store.noticesOff.collectAsStateWithLifecycle(null)
            val context = LocalContext.current
            var allowed by remember { mutableStateOf(true) }
            LifecycleResumeEffect(context) {
                allowed = Notices.allowed(context)
                onPauseOrDispose {}
            }
            AboutScreen(
                credits = AppCredits.all,
                onBack = { nav.popFrom(entry) },
                checkUpdates = checkUpdates,
                onCheckUpdates = updater::setEnabled,
                onLossless = { nav.navigate("lossless") { launchSingleTop = true } },
                notices = off?.let { hidden ->
                    NoticeKind.entries.map { kind -> AboutSwitch(kind.label, kind !in hidden) { on -> app.scope.launch { app.store.setNotice(kind, on) } } }
                }.orEmpty(),
                onAllowNotices = if (allowed) null else onAllowNotices,
            )
        }
        composable("lossless") { entry ->
            val vm = appViewModel { LosslessViewModel(it) }
            LosslessScreen(vm = vm, onBack = { nav.popFrom(entry) }, onOpen = { nav.navigate("console/$it") { launchSingleTop = true } })
        }
    }
    val current by nav.currentBackStackEntryAsState()
    val update by updater.prompt.collectAsStateWithLifecycle()
    val playing = current?.destination?.route?.startsWith("play/") == true
    val shown = update?.takeIf { !playing }
    if (shown is AppUpdate.Ready) {
        LaunchedEffect(shown) { onInstallUpdate(shown) }
    } else if (shown != null) {
        AlertDialog(
            onDismissRequest = { updater.later(shown.version) },
            title = { Text(stringResource(R.string.app_update_title)) },
            text = {
                when (shown) {
                    is AppUpdate.Downloading -> Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                        Text(stringResource(R.string.app_update_downloading, shown.version))
                        val progress = shown.progress
                        if (progress != null) LinearProgressIndicator(progress = { progress }, modifier = Modifier.fillMaxWidth())
                        else LinearProgressIndicator(modifier = Modifier.fillMaxWidth())
                    }
                    is AppUpdate.Failed -> Text(stringResource(R.string.app_update_failed, shown.version))
                    else -> Text(stringResource(R.string.app_update_available, shown.version))
                }
            },
            confirmButton = {
                if (shown !is AppUpdate.Downloading) {
                    TextButton(onClick = updater::download) {
                        Text(stringResource(if (shown is AppUpdate.Failed) R.string.app_update_retry else R.string.app_update_download))
                    }
                }
            },
            dismissButton = { TextButton(onClick = { updater.later(shown.version) }) { Text(stringResource(R.string.app_update_later)) } },
        )
    }
}

private fun NavHostController.popFrom(entry: NavBackStackEntry) {
    if (entry.lifecycle.currentState == Lifecycle.State.RESUMED) popBackStack()
}

private data class OpenRequest(val console: String, val tab: ConsoleTab)
