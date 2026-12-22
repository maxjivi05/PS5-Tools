package dev.ps5tools.remote.ui

import dev.ps5tools.remote.data.DdpReply
import dev.ps5tools.remote.data.DiscoverInfo
import dev.ps5tools.remote.data.InstallStep
import dev.ps5tools.remote.data.Jailbreak
import dev.ps5tools.remote.data.LanConsole
import dev.ps5tools.remote.data.LanState
import dev.ps5tools.remote.data.PeerProbe
import dev.ps5tools.remote.data.RpKeys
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

    private val keys = RpKeys("00", "00")
    private val found = LanConsole("192.168.1.4", ddp = DdpReply("Den", false, 1320))

    private fun home(saved: SavedConsole?, console: LanConsole, peers: List<Peer> = emptyList(), step: InstallStep? = null) =
        HomeList.build(listOfNotNull(saved), listOf(NetworkRow(console, step = step)), peers, emptyList()).single()

    @Test
    fun consoleWithoutPorts8090Or9021OffersTheJailbreak() {
        val saved = SavedConsole("a", "den", lanIp = "192.168.1.4", rp = keys)
        val awake = home(saved, found)
        assertEquals(listOf(Reach.SETUP, Jailbreak.READY), listOf(awake.reach, awake.jailbreak))
        val asleep = home(saved, found.copy(ddp = DdpReply("Den", true, 1320)))
        assertEquals(listOf(Reach.REST, Jailbreak.READY), listOf(asleep.reach, asleep.jailbreak))
        assertEquals(Jailbreak.FIRST_TIME, home(saved.copy(rp = null), found).jailbreak)
        assertEquals("lan-192.168.1.4" to Jailbreak.FIRST_TIME, home(null, found).let { it.key to it.jailbreak })
        assertEquals(Jailbreak.MANUAL, home(saved, found.copy(ddp = DdpReply("Den", false, 1400))).jailbreak)
    }

    @Test
    fun jailbrokenOrBusyConsolesDoNot() {
        val saved = SavedConsole("a", "den", lanIp = "192.168.1.4", rp = keys)
        assertEquals(Jailbreak.NONE, home(saved, found.copy(state = LanState.LOADER)).jailbreak)
        assertEquals(Jailbreak.NONE, home(saved, found.copy(state = LanState.RUNNING, info = running)).jailbreak)
        assertEquals(Jailbreak.NONE, home(saved, found, step = InstallStep.SENDING).jailbreak)
    }

    @Test
    fun consoleReachedThroughTheTailnetStaysThere() {
        val saved = SavedConsole("a", "den", lanIp = "192.168.1.4", tailnetIp = "100.1.1.1", rp = keys)
        val entry = home(saved, found, peers = listOf(Peer("den", "100.1.1.1", true)))
        assertEquals(listOf(Reach.INTERNET, null), listOf(entry.reach, entry.row))
    }
}
