package dev.ps5tools.remote.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import dev.ps5tools.remote.tailnet.Peer
import org.junit.Test

class RoutesTest {
    private val both = SavedConsole("a", "PS5", lanIp = "192.168.1.20", tailnetIp = "100.64.0.7")

    @Test
    fun prefersLanWhenItAnswers() {
        assertEquals(RouteKind.LAN, RoutePlanner.choose(both, lanAnswers = true, tailnetRunning = true, peerOnline = true))
    }

    @Test
    fun fallsBackToTailnet() {
        assertEquals(RouteKind.TAILNET, RoutePlanner.choose(both, lanAnswers = false, tailnetRunning = true, peerOnline = true))
        assertEquals(RouteKind.TAILNET, RoutePlanner.choose(both, lanAnswers = false, tailnetRunning = true, peerOnline = null))
    }

    @Test
    fun noRouteWhenNothingWorks() {
        assertNull(RoutePlanner.choose(both, lanAnswers = false, tailnetRunning = false, peerOnline = true))
        assertNull(RoutePlanner.choose(both, lanAnswers = false, tailnetRunning = true, peerOnline = false))
        assertNull(RoutePlanner.choose(both.copy(tailnetIp = null), lanAnswers = false, tailnetRunning = true, peerOnline = true))
        assertNull(RoutePlanner.choose(both.copy(lanIp = null, tailnetIp = null), lanAnswers = true, tailnetRunning = true, peerOnline = true))
    }

    @Test
    fun orbitUsesFixedPort() {
        assertEquals("http://192.168.1.20:34177/", RoutePlanner.orbit(Route(RouteKind.LAN, "192.168.1.20", 8090)).baseUrl)
        assertEquals("http://127.0.0.1:34177/", RoutePlanner.orbit(RoutePlanner.tailnet(40001)).baseUrl)
        assertEquals("http://127.0.0.1:40001/", RoutePlanner.tailnet(40001).baseUrl)
    }

    @Test
    fun parsesAddresses() {
        assertEquals("192.168.1.20" to DEFAULT_HTTP_PORT, Addresses.parse(" 192.168.1.20 "))
        assertEquals("10.0.0.2" to 9000, Addresses.parse("http://10.0.0.2:9000/"))
        assertNull(Addresses.parse("ps5.local"))
        assertNull(Addresses.parse("192.168.1.256"))
        assertNull(Addresses.parse("192.168.1.2:0"))
        assertNull(Addresses.parse("192.168.1.2:abc"))
    }

    @Test
    fun buildsHostnames() {
        assertEquals("ps5-tools-pixel-8-pro", Addresses.hostname("Pixel 8 Pro"))
        assertEquals("ps5-tools-remote", Addresses.hostname("  "))
        assertEquals(63, Addresses.hostname("x".repeat(100)).length)
    }

    @Test
    fun lanUpsertMergesByIpThenName() {
        val info = DiscoverInfo(app = "ps5-tools", name = "PS5", httpPort = 8091, remote = DiscoverRemote(true, "100.64.0.9"))
        val (list, id) = Consoles.upsertLan(listOf(both), "192.168.1.30", info) { "new" }
        assertEquals("a", id)
        assertEquals(1, list.size)
        assertEquals("192.168.1.30", list[0].lanIp)
        assertEquals(8091, list[0].httpPort)
        assertEquals("100.64.0.9", list[0].tailnetIp)
        val (added, newId) = Consoles.upsertLan(listOf(both), "192.168.1.40", info.copy(name = "Other")) { "new" }
        assertEquals("new", newId)
        assertEquals(2, added.size)
    }

    @Test
    fun peerProbesAttachToNamedConsoles() {
        val lanOnly = both.copy(tailnetIp = null)
        val probes = listOf(PeerProbe("100.64.0.5", true, "ps5"), PeerProbe("100.64.0.6", false, "PS5"))
        assertEquals("100.64.0.5", Consoles.attachPeers(listOf(lanOnly), probes)[0].tailnetIp)
        val (list, id) = Consoles.upsertPeer(listOf(lanOnly), "100.64.0.5", "PS5", 8090) { "new" }
        assertEquals("a", id)
        assertEquals("100.64.0.5", list[0].tailnetIp)
        assertEquals("192.168.1.20", list[0].lanIp)
    }

    @Test
    fun findsPeerByAddressThenByName() {
        val peers = listOf(Peer("pixel.tail1.ts.net.", "100.64.0.2", true), Peer("ps5-tools.tail1.ts.net.", "100.64.0.9", false))
        assertEquals("100.64.0.9", RoutePlanner.findPeer(SavedConsole("x", "PS5-Tools", tailnetIp = null), peers)?.ip)
        assertEquals("100.64.0.2", RoutePlanner.findPeer(SavedConsole("x", "PS5-Tools", tailnetIp = "100.64.0.2"), peers)?.ip)
        assertNull(RoutePlanner.findPeer(SavedConsole("x", "Bedroom", tailnetIp = null), peers))
        assertNull(RoutePlanner.findPeer(SavedConsole("x", "", tailnetIp = null), listOf(Peer("", "100.64.0.3", true))))
    }
}
