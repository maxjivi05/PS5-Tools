package dev.ps5tools.remote.ui

import dev.ps5tools.remote.data.LanState
import dev.ps5tools.remote.data.PeerProbe
import dev.ps5tools.remote.data.RoutePlanner
import dev.ps5tools.remote.data.SavedConsole
import dev.ps5tools.remote.tailnet.Peer

enum class Reach { LOCAL, INTERNET, SETUP, CHECKING, REST, OFFLINE }

data class HomeEntry(
    val key: String,
    val name: String,
    val reach: Reach,
    val saved: SavedConsole? = null,
    val row: NetworkRow? = null,
    val probe: PeerProbe? = null,
    val version: String? = null,
)

object HomeList {
    fun build(saved: List<SavedConsole>, rows: List<NetworkRow>, peers: List<Peer>, probes: List<PeerProbe>, resting: Set<String> = emptySet(), checking: Boolean = false): List<HomeEntry> {
        val usedRows = mutableSetOf<String>()
        val usedPeers = mutableSetOf<String>()
        val out = mutableListOf<HomeEntry>()
        for (console in saved) {
            val row = rows.firstOrNull { it.console.ip == console.lanIp && it.console.info != null }
                ?: rows.firstOrNull { r -> r.console.info?.name?.let { it.isNotBlank() && it.equals(console.name, ignoreCase = true) } == true }
            row?.let { usedRows += it.console.ip }
            val peer = RoutePlanner.findPeer(console, peers)
            peer?.let { usedPeers += it.ip }
            val reach = when {
                row != null -> Reach.LOCAL
                peer?.online == true -> Reach.INTERNET
                console.id in resting -> Reach.REST
                checking -> Reach.CHECKING
                else -> Reach.OFFLINE
            }
            out += HomeEntry("saved-" + console.id, console.name, reach, saved = console, row = row, version = row?.console?.info?.version)
        }
        for (row in rows) {
            if (row.console.ip in usedRows || row.console.shownState == LanState.NO_LOADER) continue
            val reach = if (row.console.info != null && !row.busy) Reach.LOCAL else Reach.SETUP
            out += HomeEntry("lan-" + row.console.ip, row.console.label, reach, row = row, version = row.console.info?.version)
        }
        val consolesByIp = probes.filter { it.isConsole }.associateBy { it.ip }
        for (peer in peers) {
            if (!peer.online || peer.ip in usedPeers) continue
            val probe = consolesByIp[peer.ip] ?: continue
            out += HomeEntry("peer-" + peer.ip, probe.name.ifBlank { RoutePlanner.peerName(peer.name) }, Reach.INTERNET, probe = probe)
        }
        return out.sortedBy { it.reach.ordinal }
    }
}
