package dev.ps5tools.remote.notices

import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.JobPhase
import dev.ps5tools.remote.data.LiveJob
import dev.ps5tools.remote.data.NoticeKind

interface NoticeWords {
    fun size(bytes: Long): String
    fun text(id: Int, vararg args: Any): String
}

sealed interface JobChange {
    val key: String

    data class Progress(override val key: String, val job: LiveJob, val title: String, val text: String) : JobChange
    data class Finished(override val key: String, val job: LiveJob, val title: String, val text: String) : JobChange
    data class Remove(override val key: String) : JobChange
}

class BoardUpdate(val changes: List<JobChange>, val active: List<LiveJob>, val settling: Boolean)

class JobBoard(private val words: NoticeWords) {
    private class Shown(val consoleId: String, val finished: Boolean, val signature: String)

    private val shown = HashMap<String, Shown>()
    private val runningSince = HashMap<String, Long>()

    fun update(consoleId: String, consoleName: String, jobs: List<LiveJob>, off: Set<NoticeKind>, now: Long): BoardUpdate {
        val changes = ArrayList<JobChange>()
        val active = ArrayList<LiveJob>()
        val seen = HashSet<String>()
        var settling = false
        for (job in jobs) {
            if (job.action.kind in off) continue
            val key = "$consoleId/${job.key}"
            seen += key
            val previous = shown[key]
            if (job.phase.finished) {
                if (previous == null || previous.finished) continue
                if (job.phase == JobPhase.CANCELLED) {
                    shown.remove(key)
                    changes += JobChange.Remove(key)
                } else {
                    shown[key] = Shown(consoleId, true, "")
                    changes += JobChange.Finished(key, job, job.name.ifBlank { words.text(job.action.kind.label) }, resultText(job))
                }
                continue
            }
            if (previous == null && !ready(key, job, now)) {
                settling = settling || key in runningSince
                continue
            }
            if (job.phase.keepsAlive) active += job
            val title = words.text(job.label).let { if (job.name.isBlank()) it else words.text(R.string.notices_pair, it, job.name) }
            val text = progressText(job)
            val signature = "${job.phase}|$title|$text|$consoleName"
            if (previous?.signature != signature) {
                shown[key] = Shown(consoleId, false, signature)
                changes += JobChange.Progress(key, job, title, text)
            }
        }
        changes += clear(consoleId, seen)
        return BoardUpdate(changes, active, settling)
    }

    fun clear(consoleId: String, keep: Set<String> = emptySet()): List<JobChange.Remove> {
        val gone = shown.filter { it.value.consoleId == consoleId && it.key !in keep }
        shown.keys.removeAll(gone.keys)
        runningSince.keys.removeAll { it.startsWith("$consoleId/") && it !in keep }
        return gone.filterValues { !it.finished }.keys.map { JobChange.Remove(it) }
    }

    private fun ready(key: String, job: LiveJob, now: Long): Boolean = when {
        job.preparing -> false
        !job.action.quick -> true
        job.phase != JobPhase.RUNNING -> false
        else -> now - runningSince.getOrPut(key) { now } >= QUICK_MS
    }

    private fun progressText(job: LiveJob): String = listOfNotNull(
        job.percent?.let { words.text(R.string.notices_percent, it) },
        when {
            job.total > 0 -> words.text(R.string.orbit_progress, words.size(job.received.coerceAtMost(job.total)), words.size(job.total))
            job.received > 0 -> words.size(job.received)
            else -> null
        },
        if (job.rate > 0) words.text(R.string.notices_speed, words.size(job.rate)) else null,
        job.secondsLeft?.let(::timeLeft),
    ).joinToString(SEPARATOR)

    private fun timeLeft(seconds: Long): String? {
        val minutes = (seconds + 59) / 60
        val hours = minutes / 60
        return when {
            hours > MAX_HOURS -> null
            hours == 0L -> words.text(R.string.notices_left_minutes, minutes)
            minutes % 60 == 0L -> words.text(R.string.notices_left_hours, hours)
            else -> words.text(R.string.notices_left_both, hours, minutes % 60)
        }
    }

    private fun resultText(job: LiveJob): String {
        if (job.phase == JobPhase.DONE) {
            return listOfNotNull(words.text(job.action.done), if (job.total > 0) words.size(job.total) else null).joinToString(SEPARATOR)
        }
        val failed = words.text(job.action.failed)
        val reason = job.reason?.let { words.text(it) } ?: job.error.take(ERROR_MAX)
        return if (reason.isBlank()) failed else words.text(R.string.notices_pair, failed, reason)
    }

    companion object {
        const val SEPARATOR = " · "
        const val QUICK_MS = 5_000L
        private const val MAX_HOURS = 99
        private const val ERROR_MAX = 400
    }
}
