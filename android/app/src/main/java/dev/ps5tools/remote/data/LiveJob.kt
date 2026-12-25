package dev.ps5tools.remote.data

import androidx.annotation.PluralsRes
import androidx.annotation.StringRes
import dev.ps5tools.remote.R

enum class NoticeKind(
    val key: String,
    @StringRes val label: Int,
    val progressChannel: String,
    val resultChannel: String,
    @StringRes val resultLabel: Int,
    @PluralsRes val active: Int?,
) {
    DOWNLOADS("downloads", R.string.notices_downloads, "orbit_progress", "orbit_done", R.string.notices_downloads_done, R.plurals.orbit_active),
    TRANSFERS("transfers", R.string.notices_transfers, "transfers_progress", "transfers_done", R.string.notices_transfers_done, R.plurals.transfers_active),
    SAVES("saves", R.string.notices_saves, "saves_progress", "saves_done", R.string.notices_saves_done, R.plurals.saves_active),
    REMOTE_PLAY("remote_play", R.string.remote_play, "remote_play", "remote_play_lost", R.string.notices_play_lost, null),
}

enum class JobAction(
    val kind: NoticeKind,
    @StringRes val label: Int,
    @StringRes val done: Int,
    @StringRes val failed: Int,
    val types: Set<String>,
    val quick: Boolean = false,
) {
    DOWNLOAD(NoticeKind.DOWNLOADS, R.string.orbit_status_downloading, R.string.orbit_done, R.string.orbit_failed, setOf("payloads.update", "payloads.add")),
    INSTALL(NoticeKind.TRANSFERS, R.string.job_installing, R.string.job_installed, R.string.job_install_failed, setOf("games.install")),
    STORE(NoticeKind.TRANSFERS, R.string.job_storing, R.string.job_stored, R.string.job_move_failed, setOf("games.store")),
    FETCH(NoticeKind.TRANSFERS, R.string.job_fetching, R.string.job_fetched, R.string.job_move_failed, setOf("games.fetch")),
    COPY(NoticeKind.TRANSFERS, R.string.job_copying, R.string.job_copied, R.string.job_copy_failed, setOf("fs.copy"), quick = true),
    MOVE(NoticeKind.TRANSFERS, R.string.job_moving, R.string.job_moved, R.string.job_move_failed, setOf("fs.move"), quick = true),
    EXTRACT(NoticeKind.TRANSFERS, R.string.orbit_status_extracting, R.string.job_extracted, R.string.job_extract_failed, setOf("fs.extract"), quick = true),
    COMPRESS(NoticeKind.TRANSFERS, R.string.job_compressing, R.string.job_compressed, R.string.job_compress_failed, setOf("fs.compress"), quick = true),
    BACKUP(NoticeKind.SAVES, R.string.job_backing_up, R.string.job_backed_up, R.string.job_backup_failed, setOf("backup")),
    RESTORE(NoticeKind.SAVES, R.string.job_restoring, R.string.job_restored, R.string.job_restore_failed, setOf("restore")),
    ;

    companion object {
        fun of(type: String): JobAction? = entries.firstOrNull { type in it.types }
    }
}

enum class JobPhase(val keepsAlive: Boolean, val finished: Boolean) {
    RUNNING(true, false),
    WAITING(true, false),
    PAUSED(false, false),
    DONE(false, true),
    FAILED(false, true),
    CANCELLED(false, true),
}

data class LiveJob(
    val key: String,
    val action: JobAction,
    val name: String,
    val phase: JobPhase,
    @StringRes val label: Int = action.label,
    val received: Long = 0,
    val total: Long = 0,
    val rate: Long = 0,
    val reported: Int = 0,
    @StringRes val reason: Int? = null,
    val error: String = "",
    val orbit: Boolean = false,
    val preparing: Boolean = false,
) {
    val percent: Int?
        get() = when {
            total > 0 -> (received.coerceIn(0, total) * 100 / total).toInt()
            reported > 0 -> reported
            else -> null
        }?.coerceAtMost(MAX_PERCENT)

    val secondsLeft: Long?
        get() = if (rate <= 0 || total <= received) null else (total - received + rate - 1) / rate

    private companion object {
        const val MAX_PERCENT = 99
    }
}

data class ActiveJobs(
    val counts: Map<NoticeKind, Int> = emptyMap(),
    val percent: Int? = null,
    val console: String? = null,
    val orbit: Boolean = false,
) {
    val total: Int get() = counts.values.sum()

    companion object {
        fun of(jobs: Map<String, List<LiveJob>>): ActiveJobs {
            val all = jobs.values.flatten()
            return ActiveJobs(
                counts = all.groupingBy { it.action.kind }.eachCount(),
                percent = all.mapNotNull { it.percent }.maxOrNull(),
                console = jobs.filterValues { it.isNotEmpty() }.keys.singleOrNull(),
                orbit = all.isNotEmpty() && all.all { it.orbit },
            )
        }
    }
}

sealed interface JobsResult {
    data class Jobs(val jobs: List<LiveJob>) : JobsResult
    data object Unauthorized : JobsResult
    data object Unreachable : JobsResult
}
