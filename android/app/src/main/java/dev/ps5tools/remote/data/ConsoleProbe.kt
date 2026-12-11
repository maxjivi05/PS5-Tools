package dev.ps5tools.remote.data

object ConsoleProbe {
    private const val MAX_BODY = 64 * 1024

    suspend fun discover(host: String, port: Int, timeoutMs: Int = 3_000): DiscoverInfo? {
        val reply = Http.get(host, port, "/api/discover", timeoutMs, MAX_BODY) ?: return null
        return if (reply.code == 200) Discover.parse(reply.body) else null
    }
}
