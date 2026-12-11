package dev.ps5tools.remote.tailnet

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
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
import dev.ps5tools.remote.MainActivity
import dev.ps5tools.remote.R
import dev.ps5tools.remote.app
import dev.ps5tools.remote.orbit.DownloadNotifier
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
        ServiceCompat.startForeground(this, NOTIFICATION_ID, notification(app().keepAlive.value), type)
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
        getSystemService(NotificationManager::class.java)?.notify(NOTIFICATION_ID, notification(state))
    }

    private fun notification(state: KeepAlive): Notification {
        val nm = getSystemService(NotificationManager::class.java)
        if (nm?.getNotificationChannel(CHANNEL_ID) == null) {
            nm?.createNotificationChannel(
                NotificationChannel(CHANNEL_ID, getString(R.string.notification_channel), NotificationManager.IMPORTANCE_LOW),
            )
        }
        DownloadNotifier.ensureChannels(this)
        val downloadsOnly = !state.tunnel && state.downloads > 0
        val console = state.downloadsConsole
        val open = if (state.downloads > 0 && console != null) {
            DownloadNotifier.openConsole(this, console)
        } else {
            PendingIntent.getActivity(
                this,
                0,
                Intent(this, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP),
                PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
            )
        }
        val text = if (state.downloads > 0) {
            resources.getQuantityString(R.plurals.orbit_active, state.downloads, state.downloads)
        } else {
            getString(R.string.notification_text)
        }
        val builder = NotificationCompat.Builder(this, if (downloadsOnly) DownloadNotifier.CHANNEL_PROGRESS else CHANNEL_ID)
            .setSmallIcon(R.drawable.ic_notification)
            .setContentTitle(getString(if (downloadsOnly) R.string.tab_orbit else R.string.remote_access))
            .setContentText(text)
            .setContentIntent(open)
            .setOngoing(true)
            .setSilent(true)
            .setShowWhen(false)
            .setPriority(NotificationCompat.PRIORITY_LOW)
        if (downloadsOnly) builder.setGroup(DownloadNotifier.GROUP).setGroupSummary(true)
        return builder.build()
    }

    companion object {
        private const val CHANNEL_ID = "remote_access"
        const val NOTIFICATION_ID = 1

        fun start(context: Context) {
            try {
                ContextCompat.startForegroundService(context, Intent(context, TailnetService::class.java))
            } catch (_: IllegalStateException) {
                return
            }
        }
    }
}
