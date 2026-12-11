package dev.ps5tools.remote.data

import dev.ps5tools.remote.tailnet.Ipv4
import dev.ps5tools.remote.tailnet.Peer
import dev.ps5tools.remote.tailnet.TailnetManager

enum class RouteKind { LAN, TAILNET }

data class Route(val kind: RouteKind, val host: String, val port: Int) {
    val baseUrl: String get() = "http://$host:$port/"
}

object RoutePlanner {
    const val LOOPBACK = "127.0.0.1"

    fun choose(console: SavedConsole, lanAnswers: Boolean, tailnetRunning: Boolean, peerOnline: Boolean?): RouteKind? = when {
        console.lanIp != null && lanAnswers -> RouteKind.LAN
        console.tailnetIp != null && tailnetRunning && peerOnline != false -> RouteKind.TAILNET
        else -> null
    }

    fun lan(console: SavedConsole): Route? = console.lanIp?.let { Route(RouteKind.LAN, it, console.httpPort) }

    fun tailnet(localPort: Int): Route = Route(RouteKind.TAILNET, LOOPBACK, localPort)

    fun peerName(name: String): String = name.substringBefore('.')

    fun findPeer(console: SavedConsole, peers: List<Peer>): Peer? =
        console.tailnetIp?.let { ip -> peers.firstOrNull { it.ip == ip } }
            ?: peers.firstOrNull { console.name.isNotBlank() && peerName(it.name).equals(console.name, ignoreCase = true) }

    fun orbit(route: Route): Route = when (route.kind) {
        RouteKind.LAN -> Route(RouteKind.LAN, route.host, TailnetManager.ORBIT_PORT)
        RouteKind.TAILNET -> Route(RouteKind.TAILNET, LOOPBACK, TailnetManager.ORBIT_PORT)
    }
}

object Addresses {
    fun parse(input: String): Pair<String, Int>? {
        val text = input.trim().removePrefix("http://").trimEnd('/')
        val host = text.substringBefore(':')
        val portText = text.substringAfter(':', "")
        if (!Ipv4.isLiteral(host)) return null
        if (portText.isEmpty()) return host to DEFAULT_HTTP_PORT
        val port = portText.toIntOrNull() ?: return null
        return if (port in 1..65535) host to port else null
    }

    fun hostname(model: String): String {
        val cleaned = model.lowercase()
            .map { if (it in 'a'..'z' || it in '0'..'9') it else '-' }
            .joinToString("")
            .split('-')
            .filter { it.isNotEmpty() }
            .joinToString("-")
        val name = if (cleaned.isEmpty()) "ps5-tools-remote" else "ps5-tools-$cleaned"
        return name.take(63).trimEnd('-')
    }
}

object Consoles {
    fun upsertLan(list: List<SavedConsole>, ip: String, info: DiscoverInfo, newId: () -> String): Pair<List<SavedConsole>, String> {
        val match = list.firstOrNull { it.lanIp == ip } ?: list.firstOrNull { sameName(it.name, info.name) }
        val remote = info.remoteIp
        return if (match == null) {
            val c = SavedConsole(newId(), info.name.ifBlank { ip }, ip, info.port, remote)
            (list + c) to c.id
        } else {
            val c = match.copy(
                name = info.name.ifBlank { match.name },
                lanIp = ip,
                httpPort = info.port,
                tailnetIp = remote ?: match.tailnetIp,
            )
            list.map { if (it.id == match.id) c else it } to c.id
        }
    }

    fun upsertPeer(list: List<SavedConsole>, peerIp: String, name: String, port: Int, newId: () -> String): Pair<List<SavedConsole>, String> {
        val match = list.firstOrNull { it.tailnetIp == peerIp } ?: list.firstOrNull { sameName(it.name, name) }
        return if (match == null) {
            val c = SavedConsole(newId(), name.ifBlank { peerIp }, null, port, peerIp)
            (list + c) to c.id
        } else {
            val c = match.copy(tailnetIp = peerIp, httpPort = if (match.lanIp == null) port else match.httpPort)
            list.map { if (it.id == match.id) c else it } to c.id
        }
    }

    fun attachPeers(list: List<SavedConsole>, probes: Collection<PeerProbe>): List<SavedConsole> = list.map { c ->
        if (c.tailnetIp != null) {
            c
        } else {
            val hit = probes.firstOrNull { it.isConsole && sameName(it.name, c.name) }
            if (hit == null) c else c.copy(tailnetIp = hit.ip)
        }
    }

    private fun sameName(a: String, b: String) = a.isNotBlank() && a.equals(b, ignoreCase = true)
}
