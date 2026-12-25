package dev.ps5tools.remote.data

import androidx.annotation.StringRes
import dev.ps5tools.remote.R
import kotlinx.serialization.Serializable
import kotlinx.serialization.SerializationException
import kotlinx.serialization.builtins.ListSerializer

@Serializable
data class ConsoleJob(
    val id: Int = 0,
    val type: String = "",
    val state: String = "",
    val pct: Int = 0,
    val msg: String = "",
    val detail: String = "",
    val error: String = "",
    val created: Long = 0,
    val done: Long = 0,
    val total: Long = 0,
    val rate: Long = 0,
)

object ConsoleJobs {
    private const val MAX_BODY = 1024 * 1024
    private const val SCANNING = "job.scanning"
    private const val CHECKING = "job.move_checking"

    fun parse(body: String): List<LiveJob>? = try {
        appJson.decodeFromString(ListSerializer(ConsoleJob.serializer()), body).mapNotNull(::live)
    } catch (_: SerializationException) {
        null
    } catch (_: IllegalArgumentException) {
        null
    }

    fun live(job: ConsoleJob): LiveJob? {
        val action = JobAction.of(job.type) ?: return null
        val phase = when (job.state) {
            "queued" -> JobPhase.WAITING
            "running" -> JobPhase.RUNNING
            "done" -> JobPhase.DONE
            "failed" -> JobPhase.FAILED
            "cancelled" -> JobPhase.CANCELLED
            else -> return null
        }
        val scanning = job.msg == SCANNING
        val severalSaves = action == JobAction.BACKUP && phase.finished
        return LiveJob(
            key = "ps5tools-${job.created}-${job.id}",
            action = action,
            name = if (scanning || severalSaves) "" else job.detail,
            phase = phase,
            label = when {
                phase == JobPhase.WAITING -> R.string.orbit_status_queued
                job.msg == CHECKING -> R.string.orbit_status_verifying
                else -> action.label
            },
            received = job.done.coerceAtLeast(0),
            total = job.total.coerceAtLeast(0),
            rate = job.rate.coerceAtLeast(0),
            reported = job.pct,
            reason = reason(job.error),
            preparing = action == JobAction.BACKUP && (scanning || phase == JobPhase.WAITING),
        )
    }

    @StringRes
    private fun reason(error: String): Int? = when (error) {
        "error.no_space", "error.no_space_console", "error.move_pc_space" -> R.string.reason_no_space
        "error.move_pc_gone", "error.pkg_source_gone" -> R.string.reason_device_gone
        "error.exists", "error.move_pc_exists" -> R.string.reason_exists
        "error.pkg_firmware" -> R.string.reason_firmware
        "error.pkg_needs_game" -> R.string.reason_needs_game
        "error.pkg_refused" -> R.string.reason_refused
        else -> null
    }

    suspend fun jobs(host: String, port: Int, timeoutMs: Int, cookie: String?): JobsResult {
        val headers = if (cookie == null) emptyMap() else mapOf("Cookie" to cookie)
        val reply = Http.get(host, port, "/api/jobs", timeoutMs, MAX_BODY, headers) ?: return JobsResult.Unreachable
        return when (reply.code) {
            200 -> parse(reply.body)?.let { JobsResult.Jobs(it) } ?: JobsResult.Unreachable
            401 -> JobsResult.Unauthorized
            else -> JobsResult.Unreachable
        }
    }
}
