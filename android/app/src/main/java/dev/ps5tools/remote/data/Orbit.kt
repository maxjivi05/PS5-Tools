package dev.ps5tools.remote.data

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
    val phase: OrbitPhase get() = Orbit.phase(status)
    val name: String get() = title.ifBlank { filename }.ifBlank { id }
    val receivedBytes: Long get() = received.toLong().coerceAtLeast(0)
    val totalBytes: Long get() = total.toLong().coerceAtLeast(0)
    val bytesPerSecond: Long get() = speed.toLong().coerceAtLeast(0)
}

enum class OrbitPhase(val keepsAlive: Boolean, val finished: Boolean) {
    RUNNING(true, false),
    WAITING(true, false),
    PAUSED(false, false),
    DONE(false, true),
    FAILED(false, true),
    CANCELLED(false, true),
}

sealed interface OrbitResult {
    data class Jobs(val jobs: List<OrbitJob>) : OrbitResult
    data object Unauthorized : OrbitResult
    data object Unreachable : OrbitResult
}

object Orbit {
    const val TOKEN_KEY = "orbit.pairing.v1"
    private const val MAX_BODY = 4 * 1024 * 1024

    fun phase(status: String): OrbitPhase = when (status) {
        "downloading", "verifying", "inspecting", "extracting", "waiting-extraction" -> OrbitPhase.RUNNING
        "queued", "retrying" -> OrbitPhase.WAITING
        "complete" -> OrbitPhase.DONE
        "error" -> OrbitPhase.FAILED
        "cancelled" -> OrbitPhase.CANCELLED
        else -> OrbitPhase.PAUSED
    }

    fun permille(received: Long, total: Long): Int =
        if (total <= 0) 0 else ((received.coerceIn(0, total).toDouble() / total) * 1000).toInt()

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

    suspend fun jobs(host: String, port: Int, token: String, timeoutMs: Int, hostHeader: String? = null): OrbitResult {
        val headers = buildMap {
            put("Authorization", "Bearer $token")
            if (hostHeader != null) put("Host", hostHeader)
        }
        val reply = Http.get(host, port, "/api/v1/downloads", timeoutMs, MAX_BODY, headers) ?: return OrbitResult.Unreachable
        return when (reply.code) {
            200 -> parseJobs(reply.body)?.let { OrbitResult.Jobs(it) } ?: OrbitResult.Unreachable
            401 -> OrbitResult.Unauthorized
            else -> OrbitResult.Unreachable
        }
    }
}
