package dev.ps5tools.remote.notices

import android.Manifest
import android.annotation.SuppressLint
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.os.SystemClock
import android.text.format.Formatter
import androidx.core.app.NotificationCompat
import androidx.core.app.NotificationManagerCompat
import androidx.core.content.ContextCompat
import dev.ps5tools.remote.MainActivity
import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.ActiveJobs
import dev.ps5tools.remote.data.JobAction
import dev.ps5tools.remote.data.JobPhase
import dev.ps5tools.remote.data.LiveJob
import dev.ps5tools.remote.data.NoticeKind
import dev.ps5tools.remote.data.SavedConsole

data class PlaySession(val consoleId: String, val name: String, val height: Int, val fps: Int, val tailnet: Boolean, val since: Long)

class Notices(private val context: Context) {
    private val manager = NotificationManagerCompat.from(context)
    private val board = JobBoard(object : NoticeWords {
        override fun size(bytes: Long): String = Formatter.formatShortFileSize(context, bytes)
        override fun text(id: Int, vararg args: Any): String = context.getString(id, *args)
    })
    private var session: PlaySession? = null

    @Volatile
    var off: Set<NoticeKind> = NoticeKind.entries.toSet()
        private set

    init {
        manager.createNotificationChannels(
            NoticeKind.entries.flatMap { kind ->
                listOf(
                    NotificationChannel(kind.progressChannel, context.getString(kind.label), NotificationManager.IMPORTANCE_LOW),
                    NotificationChannel(kind.resultChannel, context.getString(kind.resultLabel), NotificationManager.IMPORTANCE_DEFAULT),
                )
            },
        )
        cancelIn(NoticeKind.entries.map { it.progressChannel })
    }

    @Synchronized
    fun setOff(kinds: Set<NoticeKind>) {
        val hidden = kinds - off
        off = kinds
        cancelIn(hidden.flatMap { listOf(it.progressChannel, it.resultChannel) })
    }

    @Synchronized
    fun show(console: SavedConsole, jobs: List<LiveJob>): BoardUpdate {
        val update = board.update(console.id, console.name, jobs, off, SystemClock.elapsedRealtime())
        update.changes.forEach { change ->
            when (change) {
                is JobChange.Progress -> post(idFor(change.key), progress(console, change))
                is JobChange.Finished -> post(idFor(change.key), finished(console, change))
                is JobChange.Remove -> manager.cancel(idFor(change.key))
            }
        }
        return update
    }

    @Synchronized
    fun clear(consoleId: String) = board.clear(consoleId).forEach { manager.cancel(idFor(it.key)) }

    @Synchronized
    fun playConnected(started: PlaySession) {
        session = started
        if (NoticeKind.REMOTE_PLAY in off) return
        manager.cancel(PLAY_LOST_ID)
        val route = context.getString(if (started.tailnet) R.string.notices_play_away else R.string.notices_play_home)
        post(
            PLAY_ID,
            NotificationCompat.Builder(context, NoticeKind.REMOTE_PLAY.progressChannel)
                .setSmallIcon(R.drawable.ic_notification)
                .setContentTitle(context.getString(R.string.notices_play_connected))
                .setContentText(context.getString(R.string.notices_play_video, started.height, started.fps) + JobBoard.SEPARATOR + route)
                .setSubText(started.name)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setSilent(true)
                .setWhen(started.since)
                .setShowWhen(true)
                .setUsesChronometer(true)
                .setContentIntent(openApp(context))
                .build(),
        )
    }

    @Synchronized
    fun playEnded() {
        session = null
        manager.cancel(PLAY_ID)
    }

    @Synchronized
    fun playLost() {
        val lost = session ?: return
        playEnded()
        if (NoticeKind.REMOTE_PLAY in off) return
        post(
            PLAY_LOST_ID,
            NotificationCompat.Builder(context, NoticeKind.REMOTE_PLAY.resultChannel)
                .setSmallIcon(android.R.drawable.stat_notify_error)
                .setContentTitle(context.getString(R.string.notices_play_lost))
                .setSubText(lost.name)
                .setAutoCancel(true)
                .setCategory(NotificationCompat.CATEGORY_ERROR)
                .setContentIntent(openApp(context))
                .build(),
        )
    }

    private fun progress(console: SavedConsole, change: JobChange.Progress): Notification {
        val job = change.job
        val percent = job.percent
        val downloading = job.action == JobAction.DOWNLOAD && job.label == job.action.label
        val builder = NotificationCompat.Builder(context, job.action.kind.progressChannel)
            .setSmallIcon(if (downloading) android.R.drawable.stat_sys_download else R.drawable.ic_notification)
            .setContentTitle(change.title)
            .setContentText(change.text)
            .setSubText(console.name)
            .setProgress(PROGRESS_MAX, percent ?: 0, percent == null)
            .setOngoing(job.phase.keepsAlive)
            .setOnlyAlertOnce(true)
            .setSilent(true)
            .setShowWhen(false)
            .setCategory(NotificationCompat.CATEGORY_PROGRESS)
            .setContentIntent(openConsole(context, console.id, job.orbit))
        if (job.phase.keepsAlive) builder.setGroup(GROUP)
        return builder.build()
    }

    private fun finished(console: SavedConsole, change: JobChange.Finished): Notification {
        val done = change.job.phase == JobPhase.DONE
        return NotificationCompat.Builder(context, change.job.action.kind.resultChannel)
            .setSmallIcon(if (done) android.R.drawable.stat_sys_download_done else android.R.drawable.stat_notify_error)
            .setContentTitle(change.title)
            .setContentText(change.text)
            .setStyle(NotificationCompat.BigTextStyle().bigText(change.text))
            .setSubText(console.name)
            .setAutoCancel(true)
            .setCategory(if (done) NotificationCompat.CATEGORY_STATUS else NotificationCompat.CATEGORY_ERROR)
            .setContentIntent(openConsole(context, console.id, change.job.orbit))
            .build()
    }

    private fun cancelIn(channels: List<String>) {
        if (channels.isEmpty()) return
        manager.activeNotifications
            .filter { it.id != SERVICE_ID && it.notification.channelId in channels }
            .forEach { manager.cancel(it.id) }
    }

    @SuppressLint("MissingPermission")
    private fun post(id: Int, notification: Notification) {
        if (allowed(context)) manager.notify(id, notification)
    }

    private fun idFor(key: String): Int = key.hashCode().let { if (it in RESERVED_IDS) it + RESERVED_IDS.last + 1 else it }

    companion object {
        const val GROUP = "orbit_downloads"
        const val EXTRA_CONSOLE = "dev.ps5tools.remote.CONSOLE"
        const val EXTRA_ORBIT = "dev.ps5tools.remote.ORBIT"
        const val SERVICE_ID = 1
        private const val PLAY_ID = 2
        private const val PLAY_LOST_ID = 3
        private const val PROGRESS_MAX = 100
        private val RESERVED_IDS = 0..15

        fun permitted(context: Context): Boolean = Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU ||
            ContextCompat.checkSelfPermission(context, Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED

        fun allowed(context: Context): Boolean = permitted(context) && NotificationManagerCompat.from(context).areNotificationsEnabled()

        fun summary(context: Context, active: ActiveJobs): String {
            val counts = active.counts.mapNotNull { (kind, count) -> kind.active?.let { context.resources.getQuantityString(it, count, count) } }
            return (counts + listOfNotNull(active.percent?.let { context.getString(R.string.notices_percent, it) })).joinToString(JobBoard.SEPARATOR)
        }

        fun openApp(context: Context): PendingIntent = open(context, 0) {}

        fun openConsole(context: Context, consoleId: String, orbit: Boolean): PendingIntent =
            open(context, "$consoleId/$orbit".hashCode().let { if (it == 0) 1 else it }) {
                putExtra(EXTRA_CONSOLE, consoleId)
                putExtra(EXTRA_ORBIT, orbit)
            }

        private fun open(context: Context, request: Int, extras: Intent.() -> Unit): PendingIntent = PendingIntent.getActivity(
            context,
            request,
            Intent(context, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP).apply(extras),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
        )
    }
}
