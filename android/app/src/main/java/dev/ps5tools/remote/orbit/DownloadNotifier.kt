package dev.ps5tools.remote.orbit

import android.Manifest
import android.annotation.SuppressLint
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.text.format.Formatter
import androidx.annotation.StringRes
import androidx.core.app.NotificationCompat
import androidx.core.app.NotificationManagerCompat
import androidx.core.content.ContextCompat
import dev.ps5tools.remote.MainActivity
import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.Orbit
import dev.ps5tools.remote.data.OrbitJob
import dev.ps5tools.remote.data.OrbitPhase
import dev.ps5tools.remote.data.SavedConsole

class DownloadNotifier(private val context: Context) {
    private class Shown(val consoleId: String, val phase: OrbitPhase, val signature: String)

    private val manager = NotificationManagerCompat.from(context)
    private val shown = HashMap<String, Shown>()
    private var channelsReady = false

    fun show(console: SavedConsole, jobs: List<OrbitJob>): Int {
        var active = 0
        val seen = HashSet<String>()
        for (job in jobs) {
            val key = console.id + "/" + job.id
            seen += key
            val phase = job.phase
            val previous = shown[key]
            if (phase.keepsAlive) active++
            when {
                phase == OrbitPhase.CANCELLED -> {
                    if (previous != null && !previous.phase.finished) cancel(key)
                    shown.remove(key)
                }
                phase.finished -> {
                    if (previous != null && !previous.phase.finished) {
                        post(key, finished(console, job, phase))
                        shown[key] = Shown(console.id, phase, "")
                    }
                }
                else -> {
                    val text = progressText(job)
                    val permille = Orbit.permille(job.receivedBytes, job.totalBytes)
                    val signature = "${phase.name}|${job.name}|$text|$permille|${console.name}"
                    if (previous?.signature != signature) {
                        post(key, progress(console, job, text, permille))
                        shown[key] = Shown(console.id, phase, signature)
                    }
                }
            }
        }
        shown.entries.filter { it.value.consoleId == console.id && it.key !in seen }.map { it.key }.forEach { key ->
            if (shown.remove(key)?.phase?.finished == false) cancel(key)
        }
        return active
    }

    fun clear(consoleId: String) {
        shown.entries.filter { it.value.consoleId == consoleId }.map { it.key }.forEach { key ->
            if (shown.remove(key)?.phase?.finished == false) cancel(key)
        }
    }

    private fun progress(console: SavedConsole, job: OrbitJob, text: String, permille: Int): android.app.Notification {
        val downloading = job.status == STATUS_DOWNLOADING
        val indeterminate = job.totalBytes <= 0 || (job.phase == OrbitPhase.RUNNING && !downloading)
        val builder = NotificationCompat.Builder(context, CHANNEL_PROGRESS)
            .setSmallIcon(if (downloading) android.R.drawable.stat_sys_download else R.drawable.ic_notification)
            .setContentTitle(job.name)
            .setContentText(text)
            .setSubText(console.name)
            .setProgress(PROGRESS_MAX, permille, indeterminate)
            .setOngoing(job.phase.keepsAlive)
            .setOnlyAlertOnce(true)
            .setSilent(true)
            .setShowWhen(false)
            .setCategory(NotificationCompat.CATEGORY_PROGRESS)
            .setContentIntent(openConsole(context, console.id))
        if (job.phase.keepsAlive) builder.setGroup(GROUP)
        return builder.build()
    }

    private fun finished(console: SavedConsole, job: OrbitJob, phase: OrbitPhase): android.app.Notification {
        val done = phase == OrbitPhase.DONE
        val builder = NotificationCompat.Builder(context, CHANNEL_DONE)
            .setSmallIcon(if (done) android.R.drawable.stat_sys_download_done else android.R.drawable.stat_notify_error)
            .setContentTitle(job.name)
            .setContentText(context.getString(if (done) R.string.orbit_done else R.string.orbit_failed))
            .setSubText(console.name)
            .setAutoCancel(true)
            .setCategory(if (done) NotificationCompat.CATEGORY_STATUS else NotificationCompat.CATEGORY_ERROR)
            .setContentIntent(openConsole(context, console.id))
        if (!done && job.error.isNotBlank()) {
            builder.setStyle(
                NotificationCompat.BigTextStyle().bigText(context.getString(R.string.orbit_failed_detail, job.error.take(ERROR_MAX))),
            )
        }
        return builder.build()
    }

    private fun progressText(job: OrbitJob): String {
        if (job.status == STATUS_DOWNLOADING && job.totalBytes > 0) {
            val received = Formatter.formatShortFileSize(context, job.receivedBytes)
            val total = Formatter.formatShortFileSize(context, job.totalBytes)
            return if (job.bytesPerSecond > 0) {
                context.getString(R.string.orbit_progress_speed, received, total, Formatter.formatShortFileSize(context, job.bytesPerSecond))
            } else {
                context.getString(R.string.orbit_progress, received, total)
            }
        }
        return context.getString(statusLabel(job.status))
    }

    @SuppressLint("MissingPermission")
    private fun post(key: String, notification: android.app.Notification) {
        if (!canPost()) return
        ensureChannels(context)
        manager.notify(idFor(key), notification)
    }

    private fun cancel(key: String) {
        manager.cancel(idFor(key))
    }

    private fun canPost(): Boolean {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU &&
            ContextCompat.checkSelfPermission(context, Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
        ) {
            return false
        }
        return manager.areNotificationsEnabled()
    }

    private fun idFor(key: String): Int = key.hashCode().let { if (it in RESERVED_IDS) it + RESERVED_IDS.last + 1 else it }

    companion object {
        const val CHANNEL_PROGRESS = "orbit_progress"
        const val CHANNEL_DONE = "orbit_done"
        const val GROUP = "orbit_downloads"
        const val EXTRA_CONSOLE = "dev.ps5tools.remote.CONSOLE"
        private const val STATUS_DOWNLOADING = "downloading"
        private const val PROGRESS_MAX = 1000
        private const val ERROR_MAX = 400
        private val RESERVED_IDS = 0..15

        fun ensureChannels(context: Context) {
            val nm = context.getSystemService(NotificationManager::class.java) ?: return
            if (nm.getNotificationChannel(CHANNEL_PROGRESS) == null) {
                nm.createNotificationChannel(
                    NotificationChannel(CHANNEL_PROGRESS, context.getString(R.string.orbit_channel_progress), NotificationManager.IMPORTANCE_LOW),
                )
            }
            if (nm.getNotificationChannel(CHANNEL_DONE) == null) {
                nm.createNotificationChannel(
                    NotificationChannel(CHANNEL_DONE, context.getString(R.string.orbit_channel_done), NotificationManager.IMPORTANCE_DEFAULT),
                )
            }
        }

        fun openConsole(context: Context, consoleId: String): PendingIntent = PendingIntent.getActivity(
            context,
            consoleId.hashCode().let { if (it == 0) 1 else it },
            Intent(context, MainActivity::class.java)
                .putExtra(EXTRA_CONSOLE, consoleId)
                .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
        )

        @StringRes
        fun statusLabel(status: String): Int = when (status) {
            "downloading" -> R.string.orbit_status_downloading
            "verifying" -> R.string.orbit_status_verifying
            "inspecting" -> R.string.orbit_status_inspecting
            "extracting" -> R.string.orbit_status_extracting
            "waiting-extraction" -> R.string.orbit_status_waiting_extraction
            "queued" -> R.string.orbit_status_queued
            "retrying" -> R.string.orbit_status_retrying
            else -> R.string.state_paused
        }
    }
}
