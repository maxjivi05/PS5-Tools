package dev.ps5tools.remote.data

import androidx.annotation.StringRes
import dev.ps5tools.remote.R
import kotlinx.serialization.SerializationException
import kotlinx.serialization.Serializable
import kotlinx.serialization.builtins.ListSerializer
import kotlinx.serialization.builtins.serializer

@Serializable
data class OrbitJob(
    val id: String = "",
    val title: String = "",
    val filename: String = "",
    val status: String = "",
    val error: String = "",
    val received: Double = 0.0,
    val total: Double = 0.0,
    val speed: Double = 0.0,
) {
    val phase: JobPhase get() = Orbit.phase(status)
    val name: String get() = title.ifBlank { filename }.ifBlank { id }

    fun live(): LiveJob {
        val downloading = status == DOWNLOADING
        val counted = downloading || phase != JobPhase.RUNNING
        return LiveJob(
            key = id,
            action = JobAction.DOWNLOAD,
            name = name,
            phase = phase,
            label = Orbit.label(status),
            received = if (counted) received.toLong().coerceAtLeast(0) else 0,
            total = if (counted) total.toLong().coerceAtLeast(0) else 0,
            rate = if (downloading) speed.toLong().coerceAtLeast(0) else 0,
            error = error,
            orbit = true,
        )
    }

    companion object {
        const val DOWNLOADING = "downloading"
    }
}

object Orbit {
    const val TOKEN_KEY = "orbit.pairing.v1"
    private const val MAX_BODY = 4 * 1024 * 1024

    fun phase(status: String): JobPhase = when (status) {
        OrbitJob.DOWNLOADING, "verifying", "inspecting", "extracting", "waiting-extraction" -> JobPhase.RUNNING
        "queued", "retrying" -> JobPhase.WAITING
        "complete" -> JobPhase.DONE
        "error" -> JobPhase.FAILED
        "cancelled" -> JobPhase.CANCELLED
        else -> JobPhase.PAUSED
    }

    @StringRes
    fun label(status: String): Int = when (status) {
        OrbitJob.DOWNLOADING -> R.string.orbit_status_downloading
        "verifying" -> R.string.orbit_status_verifying
        "inspecting" -> R.string.orbit_status_inspecting
        "extracting" -> R.string.orbit_status_extracting
        "waiting-extraction" -> R.string.orbit_status_waiting_extraction
        "queued" -> R.string.orbit_status_queued
        "retrying" -> R.string.orbit_status_retrying
        else -> R.string.state_paused
    }

    fun isToken(text: String?): Boolean = text != null && text.length == 64 && text.all { it in '0'..'9' || it in 'a'..'f' || it in 'A'..'F' }

    fun tokenFromScript(result: String?): String? {
        if (result == null || result == "null") return null
        val text = try {
            appJson.decodeFromString(String.serializer(), result)
        } catch (_: SerializationException) {
            return null
        } catch (_: IllegalArgumentException) {
            return null
        }
        return text.takeIf { isToken(it) }
    }

    fun parseJobs(body: String): List<OrbitJob>? = try {
        appJson.decodeFromString(ListSerializer(OrbitJob.serializer()), body).filter { it.id.isNotEmpty() }
    } catch (_: SerializationException) {
        null
    } catch (_: IllegalArgumentException) {
        null
    }

    suspend fun jobs(host: String, port: Int, token: String, timeoutMs: Int, hostHeader: String? = null): JobsResult {
        val headers = buildMap {
            put("Authorization", "Bearer $token")
            if (hostHeader != null) put("Host", hostHeader)
        }
        val reply = Http.get(host, port, "/api/v1/downloads", timeoutMs, MAX_BODY, headers) ?: return JobsResult.Unreachable
        return when (reply.code) {
            200 -> parseJobs(reply.body)?.let { list -> JobsResult.Jobs(list.map { it.live() }) } ?: JobsResult.Unreachable
            401 -> JobsResult.Unauthorized
            else -> JobsResult.Unreachable
        }
    }
}
