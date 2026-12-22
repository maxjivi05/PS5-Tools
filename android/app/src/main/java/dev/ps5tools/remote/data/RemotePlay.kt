package dev.ps5tools.remote.data

import dev.ps5tools.remote.play.RpNative
import java.io.IOException
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import kotlinx.serialization.SerialName
import kotlinx.serialization.SerializationException
import kotlinx.serialization.Serializable

enum class Power { AWAKE, REST, UNREACHABLE }

@Serializable
data class PairReply(
    val ok: Boolean = false,
    val rc: Int = 0,
    val reason: String = "",
    @SerialName("regist_key") val registKey: String = "",
    @SerialName("rp_key") val rpKey: String = "",
    val mac: String = "",
)

@Serializable
private data class PinReply(val ok: Boolean = false, val pin: String = "", val account: String = "", val error: String = "")

@Serializable
private data class ConfirmReply(val ok: Boolean = false, val state: String = "")

sealed interface PairResult {
    data class Paired(val keys: RpKeys) : PairResult
    data class Failed(val reason: PairFailure) : PairResult
}

enum class PairFailure { NO_ACCOUNT, UNAVAILABLE, IN_USE, WRONG_PIN, OFFLINE, REFUSED, NEEDS_UPDATE }

object RemotePlay {
    private const val PROBE_MS = 1_500
    private const val PAIR_MS = 10_000
    private const val API_MS = 30_000
    private const val MAX_BODY = 16 * 1024
    private val HEADERS = mapOf("X-PS5T" to "1", "Content-Type" to "application/json")

    fun power(reply: DdpReply?): Power = when {
        reply == null -> Power.UNREACHABLE
        reply.standby -> Power.REST
        else -> Power.AWAKE
    }

    fun inUse(reason: String): Boolean = reason.endsWith("8b10", ignoreCase = true)

    suspend fun probe(host: String, timeoutMs: Int = PROBE_MS): DdpReply? = withContext(Dispatchers.IO) {
        try {
            DatagramSocket().use { socket ->
                socket.soTimeout = timeoutMs
                val target = InetAddress.getByName(host)
                socket.send(DatagramPacket(Ddp.request, Ddp.request.size, target, Ddp.PORT))
                val buf = ByteArray(2048)
                val until = System.currentTimeMillis() + timeoutMs
                while (System.currentTimeMillis() < until) {
                    val packet = DatagramPacket(buf, buf.size)
                    socket.receive(packet)
                    if (packet.address == target) return@use Ddp.parse(String(packet.data, 0, packet.length, Charsets.UTF_8))
                }
                null
            }
        } catch (_: IOException) {
            null
        }
    }

    fun failureOf(code: String): PairFailure = when (code) {
        "error.rp_no_account" -> PairFailure.NO_ACCOUNT
        "error.rp_in_use", "80108b10" -> PairFailure.IN_USE
        "80108b09" -> PairFailure.WRONG_PIN
        "error.rp_unavailable", "80108b03", "80108b11", "80108b15" -> PairFailure.UNAVAILABLE
        else -> PairFailure.REFUSED
    }

    suspend fun pair(host: String, port: Int, onPin: () -> Unit = {}): PairResult {
        val reply = Http.request("POST", host, port, "/api/remoteplay/pin", API_MS, MAX_BODY, HEADERS, "{}".toByteArray())
            ?: return PairResult.Failed(PairFailure.OFFLINE)
        if (reply.code == 404) return PairResult.Failed(PairFailure.NEEDS_UPDATE)
        val pin = decode(PinReply.serializer(), reply.body)
        if (reply.code != 200 || pin == null || !pin.ok || pin.pin.length != 8) {
            return PairResult.Failed(failureOf(pin?.error.orEmpty()))
        }
        onPin()
        val result = withContext(Dispatchers.IO) {
            RpNative.nativePair(host, pin.account, pin.pin.toInt(), PAIR_MS)
        }.let { decode(PairReply.serializer(), it) }
        if (result == null || !result.ok || result.registKey.length != 32 || result.rpKey.length != 32) {
            return PairResult.Failed(if (result == null) PairFailure.REFUSED else failureOf(result.reason))
        }
        Http.get(host, port, "/api/remoteplay/confirm", API_MS, MAX_BODY, HEADERS)?.let { decode(ConfirmReply.serializer(), it.body) }
        return PairResult.Paired(RpKeys(result.registKey, result.rpKey, result.mac))
    }

    suspend fun rest(host: String, port: Int): Boolean =
        Http.request("POST", host, port, "/api/system/rest", API_MS, MAX_BODY, HEADERS, "{}".toByteArray())?.code == 200

    suspend fun wake(host: String, keys: RpKeys): Boolean = withContext(Dispatchers.IO) {
        RpNative.nativeWake(host, keys.registKey) == 0
    }

    suspend fun awaitAwake(host: String, timeoutMs: Long, stepMs: Long = 1_000): Boolean {
        val until = System.currentTimeMillis() + timeoutMs
        while (System.currentTimeMillis() < until) {
            if (power(probe(host)) == Power.AWAKE) return true
            delay(stepMs)
        }
        return false
    }

    private fun <T> decode(serializer: kotlinx.serialization.KSerializer<T>, body: String): T? = try {
        appJson.decodeFromString(serializer, body)
    } catch (_: SerializationException) {
        null
    } catch (_: IllegalArgumentException) {
        null
    }
}
