package dev.ps5tools.remote

import android.app.Activity
import android.app.Application
import android.content.Context
import android.os.Build
import android.os.Bundle
import dev.ps5tools.remote.data.ActiveJobs
import dev.ps5tools.remote.data.Addresses
import dev.ps5tools.remote.data.AppUpdater
import dev.ps5tools.remote.data.PeerScanner
import dev.ps5tools.remote.data.LosslessFile
import dev.ps5tools.remote.data.SettingsStore
import dev.ps5tools.remote.notices.JobWatcher
import dev.ps5tools.remote.notices.Notices
import dev.ps5tools.remote.play.FrameGenTools
import dev.ps5tools.remote.tailnet.NetworkWatch
import dev.ps5tools.remote.tailnet.TailnetManager
import dev.ps5tools.remote.tailnet.TailnetService
import java.io.File
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.flow.transformLatest
import kotlinx.coroutines.delay
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.launch

data class KeepAlive(val tunnel: Boolean = false, val jobs: ActiveJobs = ActiveJobs()) {
    val service: Boolean get() = jobs.total > 0
}

@OptIn(ExperimentalCoroutinesApi::class)
class App : Application() {
    val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
    lateinit var store: SettingsStore
        private set
    lateinit var tailnet: TailnetManager
        private set
    lateinit var notices: Notices
        private set
    lateinit var jobs: JobWatcher
        private set
    lateinit var keepAlive: StateFlow<KeepAlive>
        private set
    lateinit var updater: AppUpdater
        private set
    lateinit var lossless: LosslessFile
        private set
    lateinit var network: NetworkWatch
        private set

    private val _remote = MutableStateFlow<Boolean?>(null)
    val remote: StateFlow<Boolean?> = _remote.asStateFlow()
    private val visible = MutableStateFlow(false)
    private val _notificationAsks = MutableSharedFlow<Unit>(extraBufferCapacity = 1)
    val notificationAsks: SharedFlow<Unit> = _notificationAsks.asSharedFlow()
    private var started = 0

    override fun onCreate() {
        super.onCreate()
        store = SettingsStore(this)
        val hostname = Addresses.hostname(Build.MODEL ?: "")
        tailnet = TailnetManager(File(filesDir, "tailnet")) { hostname }
        notices = Notices(this)
        jobs = JobWatcher(scope, store, tailnet, notices, visible)
        val present = visible.transformLatest { shown ->
            if (!shown) delay(AWAY_GRACE_MS)
            emit(shown)
        }.distinctUntilChanged()
        keepAlive = combine(_remote, present, jobs.active) { remote, here, active ->
            KeepAlive(tunnel = remote == true && (here || active.total > 0), jobs = active)
        }.stateIn(scope, SharingStarted.Eagerly, KeepAlive())
        network = NetworkWatch(this, tailnet)
        network.start()
        scope.launch {
            keepAlive.map { it.tunnel }.distinctUntilChanged().collect { on ->
                if (on) tailnet.startAsync() else tailnet.stopAsync()
            }
        }
        PeerScanner(scope, tailnet, store).start()
        jobs.start()
        scope.launch {
            combine(jobs.active, visible) { active, shown -> active.total > 0 && shown }.first { it }
            askForNotifications()
        }
        lossless = LosslessFile(File(filesDir, LOSSLESS_DIR), scope, FrameGenTools)
        updater = AppUpdater(File(cacheDir, UPDATES_DIR), BuildConfig.VERSION_NAME, store, scope).also { it.start() }
        scope.launch {
            val saved = store.remoteAccess.first()
            _remote.compareAndSet(null, saved)
        }
        scope.launch {
            combine(keepAlive, visible) { state, shown -> state.service && shown }.distinctUntilChanged().collect { need ->
                if (need) TailnetService.start(this@App)
            }
        }
        registerActivityLifecycleCallbacks(Visibility())
    }

    fun askForNotifications() {
        _notificationAsks.tryEmit(Unit)
    }

    fun setRemoteAccess(on: Boolean) {
        _remote.value = on
        scope.launch { store.setRemoteAccess(on) }
    }

    fun signOut() {
        _remote.value = false
        tailnet.signOutAsync()
        scope.launch {
            store.setRemoteAccess(false)
            store.clearProbes()
        }
    }

    private inner class Visibility : ActivityLifecycleCallbacks {
        override fun onActivityStarted(activity: Activity) {
            started++
            visible.value = true
        }

        override fun onActivityStopped(activity: Activity) {
            started = (started - 1).coerceAtLeast(0)
            visible.value = started > 0
        }

        override fun onActivityCreated(activity: Activity, savedInstanceState: Bundle?) = Unit
        override fun onActivityResumed(activity: Activity) = Unit
        override fun onActivityPaused(activity: Activity) = Unit
        override fun onActivitySaveInstanceState(activity: Activity, outState: Bundle) = Unit
        override fun onActivityDestroyed(activity: Activity) = Unit
    }
}

fun Context.app(): App = applicationContext as App

private const val AWAY_GRACE_MS = 30_000L
private const val LOSSLESS_DIR = "lossless"
private const val UPDATES_DIR = "updates"
