package dev.ps5tools.remote.data

import dev.ps5tools.remote.tailnet.Ipv4
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.SerializationException
import kotlinx.serialization.json.Json

const val DEFAULT_HTTP_PORT = 8090
const val ORBIT_SERVICE = "orbit"
const val ORBIT_PORT = 34177
const val PLDMGR_SERVICE = "pldmgr"

@Serializable
data class DiscoverService(
    val id: String = "",
    val name: String = "",
    val port: Int = 0,
    val path: String = "/",
    val available: Boolean = false,
    val tailnet: Boolean = true,
)

@Serializable
data class DiscoverRemote(
    val enabled: Boolean = false,
    val ip: String = "",
    @SerialName("remote_play") val remotePlay: Boolean = false,
)

@Serializable
data class DiscoverInfo(
    val app: String = "",
    val version: String = "",
    val name: String = "",
    @SerialName("http_port") val httpPort: Int = DEFAULT_HTTP_PORT,
    val tunnel: Boolean = false,
    val services: List<DiscoverService> = emptyList(),
    val remote: DiscoverRemote? = null,
) {
    val isPs5Tools: Boolean get() = app == "ps5-tools"
    val orbitAvailable: Boolean get() = services.any { it.id == ORBIT_SERVICE && it.available }
    val pldmgrAvailable: Boolean get() = services.any { it.id == PLDMGR_SERVICE && it.available }
    val webServices: List<DiscoverService>
        get() = services.filter { it.available && it.port in 1..65535 && it.port != port && it.id.isNotBlank() }.distinctBy { it.id }
    val port: Int get() = if (httpPort in 1..65535) httpPort else DEFAULT_HTTP_PORT
    val remoteIp: String? get() = remote?.takeIf { it.enabled }?.ip?.takeIf { Ipv4.isLiteral(it) }
}

@Serializable
data class SavedConsole(
    val id: String,
    val name: String,
    val lanIp: String? = null,
    val httpPort: Int = DEFAULT_HTTP_PORT,
    val tailnetIp: String? = null,
    val localPort: Int = 0,
    val orbitToken: String? = null,
    val rp: RpKeys? = null,
)

@Serializable
data class RpKeys(
    @SerialName("regist_key") val registKey: String,
    @SerialName("rp_key") val rpKey: String,
    val mac: String = "",
)

@Serializable
data class PeerProbe(
    val ip: String,
    val isConsole: Boolean,
    val name: String = "",
    val httpPort: Int = DEFAULT_HTTP_PORT,
    val checkedAt: Long = 0,
)

val appJson = Json {
    ignoreUnknownKeys = true
    explicitNulls = false
    coerceInputValues = true
}

object Discover {
    fun parse(body: String): DiscoverInfo? = try {
        appJson.decodeFromString(DiscoverInfo.serializer(), body).takeIf { it.isPs5Tools }
    } catch (_: SerializationException) {
        null
    } catch (_: IllegalArgumentException) {
        null
    }
}
