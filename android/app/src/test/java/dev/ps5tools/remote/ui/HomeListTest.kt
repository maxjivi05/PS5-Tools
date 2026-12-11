package dev.ps5tools.remote.ui

import dev.ps5tools.remote.data.DiscoverInfo
import dev.ps5tools.remote.data.LanConsole
import dev.ps5tools.remote.data.LanState
import dev.ps5tools.remote.data.PeerProbe
import dev.ps5tools.remote.data.SavedConsole
import dev.ps5tools.remote.tailnet.Peer
import org.junit.Assert.assertEquals
import org.junit.Test

class HomeListTest {
    private val running = DiscoverInfo(app = "ps5-tools", version = "0.1.13", name = "ps5-tools")

    @Test
    fun savedConsoleSeenOnLanIsOneLocalEntry() {
        val saved = SavedConsole("a", "ps5-tools", lanIp = "192.168.50.95", tailnetIp = "100.92.13.119")
        val row = NetworkRow(LanConsole("192.168.50.95", state = LanState.RUNNING, info = running))
        val peers = listOf(Peer("ps5-tools", "100.92.13.119", true), Peer("ubuntu", "100.88.235.102", true), Peer("phone", "100.99.162.54", false))
        val list = HomeList.build(listOf(saved), listOf(row), peers, listOf(PeerProbe("100.92.13.119", true)))
        assertEquals(listOf("saved-a"), list.map { it.key })
        assertEquals(Reach.LOCAL, list[0].reach)
    }

    @Test
    fun onlyConsolesFromTheTailnetAndOrderedByReach() {
        val saved = listOf(SavedConsole("off", "attic"), SavedConsole("net", "den", tailnetIp = "100.1.1.1"))
        val rows = listOf(
            NetworkRow(LanConsole("192.168.1.9", state = LanState.LOADER)),
            NetworkRow(LanConsole("192.168.1.7", state = LanState.NO_LOADER)),
            NetworkRow(LanConsole("192.168.1.5", state = LanState.RUNNING, info = running.copy(name = "living"))),
        )
        val peers = listOf(Peer("den", "100.1.1.1", true), Peer("office", "100.2.2.2", true), Peer("laptop", "100.3.3.3", true))
        val probes = listOf(PeerProbe("100.2.2.2", true, name = "office"), PeerProbe("100.3.3.3", false))
        val list = HomeList.build(saved, rows, peers, probes)
        assertEquals(listOf("lan-192.168.1.5", "saved-net", "peer-100.2.2.2", "lan-192.168.1.9", "saved-off"), list.map { it.key })
        assertEquals(listOf(Reach.LOCAL, Reach.INTERNET, Reach.INTERNET, Reach.SETUP, Reach.OFFLINE), list.map { it.reach })
    }

    @Test
    fun restingConsoleSitsAboveOffline() {
        val saved = listOf(SavedConsole("off", "attic", lanIp = "192.168.1.3"), SavedConsole("zz", "den", lanIp = "192.168.1.4"))
        val list = HomeList.build(saved, emptyList(), emptyList(), emptyList(), resting = setOf("zz"))
        assertEquals(listOf(Reach.REST, Reach.OFFLINE), list.map { it.reach })
        assertEquals("saved-zz", list[0].key)
    }

    @Test
    fun unseenConsoleIsCheckingUntilTheFirstScanEnds() {
        val saved = listOf(SavedConsole("a", "attic"), SavedConsole("b", "den"))
        val list = HomeList.build(saved, emptyList(), emptyList(), emptyList(), resting = setOf("b"), checking = true)
        assertEquals(listOf(Reach.CHECKING, Reach.REST), list.map { it.reach })
        assertEquals(Reach.OFFLINE, HomeList.build(saved.take(1), emptyList(), emptyList(), emptyList()).single().reach)
    }
}
