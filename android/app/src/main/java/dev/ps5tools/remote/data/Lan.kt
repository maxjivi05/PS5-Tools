package dev.ps5tools.remote.data

enum class LanState { NO_LOADER, LOADER, RUNNING, OUTDATED }

data class LanConsole(
    val ip: String,
    val name: String? = null,
    val state: LanState? = null,
    val info: DiscoverInfo? = null,
    val loader: Boolean? = null,
    val pldmgr: String? = null,
    val ddp: DdpReply? = null,
) {
    val shownState: LanState get() = state ?: LanState.NO_LOADER

    val label: String get() = info?.name?.takeIf { it.isNotBlank() } ?: name?.takeIf { it.isNotBlank() } ?: ip

    fun merge(other: LanConsole): LanConsole = LanConsole(
        ip = ip,
        name = other.name ?: name,
        state = other.state ?: state,
        info = other.info ?: info,
        loader = other.loader ?: loader,
        pldmgr = other.pldmgr ?: pldmgr,
        ddp = other.ddp ?: ddp,
    )

    val jailbroken: Boolean get() = info != null || shownState != LanState.NO_LOADER

    val asleep: Boolean get() = !jailbroken && ddp?.standby == true

    val viaPldmgr: Boolean get() = pldmgr != null

    companion object {
        fun probed(ip: String, loader: Boolean, info: DiscoverInfo?, bundled: String?, pldmgr: String? = null): LanConsole? {
            val state = when {
                info != null -> if (Versions.newer(bundled, info.version)) LanState.OUTDATED else LanState.RUNNING
                loader || pldmgr != null -> LanState.LOADER
                else -> return null
            }
            return LanConsole(ip, state = state, info = info, loader = loader, pldmgr = pldmgr)
        }
    }
}

object Subnet {
    private const val MIN_PREFIX = 24
    private const val MAX_PREFIX = 30

    fun toInt(ip: String): Int? {
        val parts = ip.split('.')
        if (parts.size != 4) return null
        var v = 0
        for (p in parts) {
            val n = p.toIntOrNull() ?: return null
            if (n !in 0..255 || p.length > 3) return null
            v = (v shl 8) or n
        }
        return v
    }

    fun toIp(v: Int): String = "${v ushr 24 and 255}.${v ushr 16 and 255}.${v ushr 8 and 255}.${v and 255}"

    private fun mask(prefix: Int): Int = -1 shl (32 - prefix.coerceIn(MIN_PREFIX, MAX_PREFIX))

    fun hosts(self: String, prefix: Int): List<String> {
        val v = toInt(self) ?: return emptyList()
        val m = mask(prefix)
        val net = v and m
        val size = m.inv() + 1
        return (1 until size - 1).map { net + it }.filter { it != v }.map(::toIp)
    }

    fun broadcast(self: String, prefix: Int): String? = toInt(self)?.let { toIp(it or mask(prefix).inv()) }
}

data class DdpReply(val name: String, val standby: Boolean, val firmware: Int? = null)

object Ddp {
    const val PORT = 9302
    val request: ByteArray = "SRCH * HTTP/1.1\ndevice-discovery-protocol-version:00030010\n".toByteArray(Charsets.US_ASCII)

    fun parse(text: String): DdpReply? {
        val lines = text.split('\n').map { it.trim('\r', ' ', '\u0000') }
        val status = lines.firstOrNull()?.split(' ')?.getOrNull(1)?.toIntOrNull() ?: return null
        val fields = lines.drop(1).mapNotNull { line ->
            val i = line.indexOf(':')
            if (i <= 0) null else line.substring(0, i).trim().lowercase() to line.substring(i + 1).trim()
        }.toMap()
        if (!fields["host-type"].equals("PS5", ignoreCase = true)) return null
        return DdpReply(fields["host-name"].orEmpty(), status == 620, Firmware.parse(fields["system-version"]))
    }
}

object Loader {
    const val PORT = 9021

    fun rejected(reply: String): Boolean = Regex("""\[elfldr\.elf] (Error|Unknown)""").containsMatchIn(reply)
}
