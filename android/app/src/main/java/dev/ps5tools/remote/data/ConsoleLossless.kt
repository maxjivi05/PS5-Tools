package dev.ps5tools.remote.data

import java.io.InputStream
import kotlinx.serialization.SerialName
import kotlinx.serialization.SerializationException
import kotlinx.serialization.Serializable

@Serializable
data class ConsoleLosslessState(
    val imported: Boolean = false,
    val lsfg3: Boolean = false,
    val lsfg4: Boolean = false,
    @SerialName("console_ready") val ready: Boolean = false,
)

@Serializable
private data class LosslessRefusal(val error: String = "")

enum class ConsoleLosslessError { SIGN_IN, NOT_LOSSLESS, NO_SPACE, FAILED, OFFLINE }

sealed interface ConsoleLosslessReply {
    data class Known(val state: ConsoleLosslessState) : ConsoleLosslessReply
    data class Refused(val error: ConsoleLosslessError) : ConsoleLosslessReply
    data object Unsupported : ConsoleLosslessReply
}

class ConsoleLossless(private val host: String, private val port: Int, private val cookie: () -> String?) {
    suspend fun state(): ConsoleLosslessReply = parse(Http.request("GET", host, port, PATH, API_MS, MAX_BODY, headers()))

    suspend fun remove(): ConsoleLosslessReply = parse(Http.request("DELETE", host, port, PATH, API_MS, MAX_BODY, headers()))

    suspend fun send(size: Long, open: () -> InputStream?, onProgress: (Float) -> Unit): ConsoleLosslessReply {
        if (size !in 1..LOSSLESS_MAX_BYTES) return ConsoleLosslessReply.Refused(ConsoleLosslessError.NOT_LOSSLESS)
        val before = state()
        if (before !is ConsoleLosslessReply.Known) return before
        val type = mapOf("Content-Type" to "application/octet-stream")
        val reply = Http.upload("PUT", host, port, PATH, SEND_MS, MAX_BODY, headers() + type, size, open) { onProgress(it.toFloat() / size) }
        if (reply != null) return parse(reply)
        val after = state()
        return if (after is ConsoleLosslessReply.Known) ConsoleLosslessReply.Refused(ConsoleLosslessError.FAILED) else after
    }

    private fun headers(): Map<String, String> {
        val sent = cookie()?.takeIf { value -> value.isNotBlank() && value.none { it == '\r' || it == '\n' } }
        return mapOf("X-PS5T" to "1") + if (sent != null) mapOf("Cookie" to sent) else emptyMap()
    }

    companion object {
        private const val PATH = "/api/lossless"
        private const val API_MS = 10_000
        private const val SEND_MS = 60_000
        private const val MAX_BODY = 16 * 1024

        fun parse(reply: HttpReply?): ConsoleLosslessReply = when (reply?.code) {
            null -> ConsoleLosslessReply.Refused(ConsoleLosslessError.OFFLINE)
            200 -> decode(ConsoleLosslessState.serializer(), reply.body)?.let(ConsoleLosslessReply::Known)
                ?: ConsoleLosslessReply.Refused(ConsoleLosslessError.FAILED)
            401 -> ConsoleLosslessReply.Refused(ConsoleLosslessError.SIGN_IN)
            404 -> ConsoleLosslessReply.Unsupported
            else -> ConsoleLosslessReply.Refused(errorOf(decode(LosslessRefusal.serializer(), reply.body)?.error))
        }

        private fun errorOf(key: String?): ConsoleLosslessError = when (key) {
            "lossless.too_large", "lossless.not_dll", "lossless.not_lossless", "lossless.bad_pack" -> ConsoleLosslessError.NOT_LOSSLESS
            "lossless.no_space" -> ConsoleLosslessError.NO_SPACE
            else -> ConsoleLosslessError.FAILED
        }

        private fun <T> decode(serializer: kotlinx.serialization.KSerializer<T>, body: String): T? = try {
            appJson.decodeFromString(serializer, body)
        } catch (_: SerializationException) {
            null
        } catch (_: IllegalArgumentException) {
            null
        }
    }
}
