package dev.ps5tools.remote.ui

import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.ORBIT_SERVICE
import dev.ps5tools.remote.data.Route
import dev.ps5tools.remote.data.RouteKind
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class ConsoleStateTest {
    private val orbit = ConsoleTab(ORBIT_SERVICE, "Orbit", 34177)
    private val ftp = ConsoleTab("ftp", "FTP", 2121, "/", false)
    private val web = ConsoleTab("web", "Web", 8081)
    private val lan = Route(RouteKind.LAN, "192.168.1.5", 8080)

    private fun ready(tab: ConsoleTab, vararg pages: ConsoleTab) = ConsoleUi(
        phase = Phase.READY,
        tab = tab,
        services = listOf(orbit, ftp, web),
        route = lan,
        pages = pages.associateWith { Page("http://192.168.1.5:${if (it == ConsoleTab.PS5TOOLS) 8080 else it.port}/") },
    )

    @Test
    fun removingTheSelectedTabFallsBackToPs5ToolsAndDropsItsPage() {
        val ui = ready(ftp, ConsoleTab.PS5TOOLS, ftp, orbit).copy(failed = setOf(ftp))
        val next = ConsoleState.withServices(ui, listOf(orbit, web))
        assertEquals(ConsoleTab.PS5TOOLS, next.tab)
        assertEquals(setOf(ConsoleTab.PS5TOOLS, orbit), next.pages.keys)
        assertTrue(next.failed.isEmpty())
        assertEquals(listOf(ConsoleTab.PS5TOOLS, orbit, web), next.tabs)
    }

    @Test
    fun removingAnotherTabKeepsSelectionAndOtherPages() {
        val ui = ready(orbit, ConsoleTab.PS5TOOLS, ftp, orbit).copy(message = R.string.error_orbit_port_busy)
        val next = ConsoleState.withServices(ui, listOf(orbit))
        assertEquals(orbit, next.tab)
        assertEquals(setOf(ConsoleTab.PS5TOOLS, orbit), next.pages.keys)
        assertEquals(R.string.error_orbit_port_busy, next.message)
    }

    @Test
    fun serviceThatMovedPortLosesItsStalePage() {
        val ui = ready(web, ConsoleTab.PS5TOOLS, web)
        val moved = ConsoleTab("web", "Web", 9090)
        val next = ConsoleState.withServices(ui, listOf(orbit, ftp, moved))
        assertEquals(web, next.tab)
        assertEquals(9090, next.tab.port)
        assertFalse(web in next.pages)
    }

    @Test
    fun gonePortsOnlyListsPortsNoLongerServed() {
        assertEquals(setOf(2121), ConsoleState.gonePorts(listOf(orbit, ftp, web), listOf(orbit, web)))
        assertEquals(setOf(8081), ConsoleState.gonePorts(listOf(web), listOf(ConsoleTab("web", "Web", 9090))))
        assertTrue(ConsoleState.gonePorts(listOf(orbit, web), listOf(web, orbit)).isEmpty())
    }

    @Test
    fun retargetKeepsUnchangedPagesAndReloadsFailedOnes() {
        val ui = ready(ConsoleTab.PS5TOOLS, ConsoleTab.PS5TOOLS, orbit).copy(failed = setOf(orbit))
        val next = ConsoleState.retarget(ui, emptyMap())
        assertEquals(ui.pages[ConsoleTab.PS5TOOLS], next.pages[ConsoleTab.PS5TOOLS])
        assertEquals(1, next.pages.getValue(orbit).nonce)
        assertTrue(next.failed.isEmpty())
    }

    @Test
    fun retargetMovesPagesToTheNewRouteWithoutReloadNonce() {
        val ui = ready(ConsoleTab.PS5TOOLS, ConsoleTab.PS5TOOLS, web)
        val next = ConsoleState.retarget(ui, mapOf(ConsoleTab.PS5TOOLS to "http://127.0.0.1:41000/", web to null))
        assertEquals(Page("http://127.0.0.1:41000/"), next.pages[ConsoleTab.PS5TOOLS])
        assertFalse(web in next.pages)
        assertNull(next.message)
    }

    @Test
    fun retargetFlagsTheCurrentTabWhenItCannotBeReached() {
        val ui = ready(web, ConsoleTab.PS5TOOLS, web)
        val next = ConsoleState.retarget(ui, mapOf(web to null))
        assertEquals(R.string.error_offline, next.message)
    }

    @Test
    fun rerouteWaitsForRepeatedFailuresUnlessForced() {
        assertFalse(ConsoleState.shouldReroute(1, forced = false))
        assertTrue(ConsoleState.shouldReroute(ConsoleState.REROUTE_AFTER, forced = false))
        assertTrue(ConsoleState.shouldReroute(0, forced = true))
    }

    @Test
    fun backoffDoublesUpToThirtySeconds() {
        assertEquals(listOf(2_000L, 4_000L, 8_000L, 16_000L, 30_000L, 30_000L, 30_000L), (0..6).map(ConsoleState::backoffMs))
    }

    @Test
    fun linksToKnownServicesSwitchTabs() {
        val ui = ready(ConsoleTab.PS5TOOLS, ConsoleTab.PS5TOOLS, orbit)
        val hosts = setOf("192.168.1.5", "100.64.0.7")
        assertEquals(orbit, ConsoleState.tabForLink("192.168.1.5", 34177, ui, hosts, 8080, 34177))
        assertEquals(web, ConsoleState.tabForLink("100.64.0.7", 8081, ui, hosts, 8080, 34177))
        assertEquals(ConsoleTab.PS5TOOLS, ConsoleState.tabForLink("100.64.0.7", 8080, ui, hosts, 8080, 34177))
        assertNull(ConsoleState.tabForLink("example.com", 80, ui, hosts, 8080, 34177))
        assertNull(ConsoleState.tabForLink("192.168.1.5", 22, ui, hosts, 8080, 34177))
    }

    @Test
    fun linksMatchLoopbackPagesByHostAndPort() {
        val ui = ready(ConsoleTab.PS5TOOLS).copy(pages = mapOf(web to Page("http://127.0.0.1:43001/")))
        assertEquals(web, ConsoleState.tabForLink("127.0.0.1", 43001, ui, emptySet(), 8080, 34177))
        assertNull(ConsoleState.tabForLink("127.0.0.1", 43002, ui, emptySet(), 8080, 34177))
    }
}
