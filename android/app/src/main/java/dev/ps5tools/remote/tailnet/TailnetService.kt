package dev.ps5tools.remote.tailnet

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import androidx.core.app.NotificationCompat
import androidx.core.app.ServiceCompat
import androidx.core.content.ContextCompat
import dev.ps5tools.remote.KeepAlive
import dev.ps5tools.remote.R
import dev.ps5tools.remote.app
import dev.ps5tools.remote.notices.Notices
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch

class TailnetService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private var observing: Job? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val type = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
            ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE
        } else {
            0
        }
        ServiceCompat.startForeground(this, Notices.SERVICE_ID, notification(app().keepAlive.value), type)
        if (observing == null) {
            observing = scope.launch { app().keepAlive.collect { apply(it) } }
        }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        scope.cancel()
        observing = null
        super.onDestroy()
    }

    private fun apply(state: KeepAlive) {
        if (!state.service) {
            ServiceCompat.stopForeground(this, ServiceCompat.STOP_FOREGROUND_REMOVE)
            stopSelf()
            return
        }
        getSystemService(NotificationManager::class.java)?.notify(Notices.SERVICE_ID, notification(state))
    }

    private fun notification(state: KeepAlive): Notification {
        val nm = getSystemService(NotificationManager::class.java)
        if (nm?.getNotificationChannel(CHANNEL_ID) == null) {
            nm?.createNotificationChannel(
                NotificationChannel(CHANNEL_ID, getString(R.string.notification_channel), NotificationManager.IMPORTANCE_LOW),
            )
        }
        val jobs = state.jobs
        val kind = jobs.counts.keys.firstOrNull()
        val jobsOnly = kind != null && !state.tunnel
        val console = jobs.console
        val title = when {
            !jobsOnly -> R.string.remote_access
            jobs.counts.size == 1 -> kind.label
            else -> R.string.app_name
        }
        val builder = NotificationCompat.Builder(this, if (jobsOnly) kind.progressChannel else CHANNEL_ID)
            .setSmallIcon(R.drawable.ic_notification)
            .setContentTitle(getString(title))
            .setContentText(if (kind != null) Notices.summary(this, jobs) else getString(R.string.notification_text))
            .setContentIntent(if (console != null) Notices.openConsole(this, console, jobs.orbit) else Notices.openApp(this))
            .setOngoing(true)
            .setSilent(true)
            .setShowWhen(false)
            .setPriority(NotificationCompat.PRIORITY_LOW)
        if (jobsOnly) builder.setGroup(Notices.GROUP).setGroupSummary(true)
        return builder.build()
    }

    companion object {
        private const val CHANNEL_ID = "remote_access"

        fun start(context: Context) {
            try {
                ContextCompat.startForegroundService(context, Intent(context, TailnetService::class.java))
            } catch (_: IllegalStateException) {
                return
            }
        }
    }
}
