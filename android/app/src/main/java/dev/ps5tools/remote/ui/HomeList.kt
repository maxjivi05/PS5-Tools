package dev.ps5tools.remote.ui

import dev.ps5tools.remote.BuildConfig
import dev.ps5tools.remote.data.Jailbreak
import dev.ps5tools.remote.data.JailbreakRange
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
    val jailbreak: Jailbreak = Jailbreak.NONE,
) {
    val hasOptions: Boolean get() = saved != null || row?.console?.info != null
}

object HomeList {
    val jailbreakRange = JailbreakRange(BuildConfig.JAILBREAK_MIN, BuildConfig.JAILBREAK_MAX, BuildConfig.JAILBREAK_KNOWN_MAX)

    fun build(saved: List<SavedConsole>, rows: List<NetworkRow>, peers: List<Peer>, probes: List<PeerProbe>, resting: Set<String> = emptySet(), checking: Boolean = false): List<HomeEntry> {
        val usedRows = mutableSetOf<String>()
        val usedPeers = mutableSetOf<String>()
        val out = mutableListOf<HomeEntry>()
        for (console in saved) {
            val peer = RoutePlanner.findPeer(console, peers)
            val row = rows.firstOrNull { it.console.ip == console.lanIp && it.console.info != null }
                ?: rows.firstOrNull { r -> r.console.info?.name?.let { it.isNotBlank() && it.equals(console.name, ignoreCase = true) } == true }
                ?: rows.firstOrNull { peer?.online != true && it.console.ip == console.lanIp && (it.console.ddp != null || it.console.jailbroken) }
            row?.let { usedRows += it.console.ip }
            peer?.let { usedPeers += it.ip }
            val reach = when {
                row?.console?.info != null -> Reach.LOCAL
                peer?.online == true -> Reach.INTERNET
                console.id in resting || row?.console?.asleep == true -> Reach.REST
                row != null -> Reach.SETUP
                checking -> Reach.CHECKING
                else -> Reach.OFFLINE
            }
            out += HomeEntry("saved-" + console.id, console.name, reach, saved = console, row = row, version = row?.console?.info?.version, jailbreak = row?.let { jailbreak(it, console) } ?: Jailbreak.NONE)
        }
        val savedIps = saved.mapNotNull { it.lanIp }.toSet()
        for (row in rows) {
            val plain = row.console.shownState == LanState.NO_LOADER
            if (row.console.ip in usedRows || (plain && (row.console.ip in savedIps || jailbreak(row, null) == Jailbreak.NONE))) continue
            out += lan(row, null)
        }
        val consolesByIp = probes.filter { it.isConsole }.associateBy { it.ip }
        for (peer in peers) {
            if (!peer.online || peer.ip in usedPeers) continue
            val probe = consolesByIp[peer.ip] ?: continue
            out += HomeEntry("peer-" + peer.ip, probe.name.ifBlank { RoutePlanner.peerName(peer.name) }, Reach.INTERNET, probe = probe)
        }
        return out.sortedBy { it.reach.ordinal }
    }

    fun lan(row: NetworkRow, saved: SavedConsole?): HomeEntry {
        val reach = when {
            row.console.info != null && !row.busy -> Reach.LOCAL
            row.console.asleep && !row.busy -> Reach.REST
            else -> Reach.SETUP
        }
        return HomeEntry("lan-" + row.console.ip, row.console.label, reach, saved = saved, row = row, version = row.console.info?.version, jailbreak = jailbreak(row, saved))
    }

    private fun jailbreak(row: NetworkRow, saved: SavedConsole?): Jailbreak =
        if (row.busy || row.done || row.console.jailbroken) Jailbreak.NONE else jailbreakRange.offer(row.console.ddp?.firmware, saved?.rp != null)
}
