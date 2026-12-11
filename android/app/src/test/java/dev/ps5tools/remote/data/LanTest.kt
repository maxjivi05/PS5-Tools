package dev.ps5tools.remote.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class LanTest {
    @Test
    fun subnetSkipsNetworkBroadcastAndSelf() {
        val hosts = Subnet.hosts("192.168.1.20", 24)
        assertEquals(253, hosts.size)
        assertEquals("192.168.1.1", hosts.first())
        assertEquals("192.168.1.254", hosts.last())
        assertFalse("192.168.1.20" in hosts)
        assertEquals("192.168.1.255", Subnet.broadcast("192.168.1.20", 24))
    }

    @Test
    fun wideSubnetsScanOnlyOwnSlash24() {
        val hosts = Subnet.hosts("10.0.5.9", 16)
        assertEquals(253, hosts.size)
        assertTrue(hosts.all { it.startsWith("10.0.5.") })
        assertEquals("10.0.5.255", Subnet.broadcast("10.0.5.9", 16))
    }

    @Test
    fun narrowSubnetsStayNarrow() {
        assertEquals(listOf("192.168.1.9", "192.168.1.10", "192.168.1.11", "192.168.1.13", "192.168.1.14"), Subnet.hosts("192.168.1.12", 29))
        assertEquals(5, Subnet.hosts("192.168.1.12", 29).size)
        assertTrue(Subnet.hosts("nope", 24).isEmpty())
        assertNull(Subnet.toInt("1.2.3.256"))
    }

    @Test
    fun ddpReplyParsed() {
        val ok = Ddp.parse("HTTP/1.1 200 Ok\r\nhost-id:ABC\r\nhost-type:PS5\r\nhost-name:Living Room\r\n")
        assertEquals(DdpReply("Living Room", false), ok)
        assertEquals(true, Ddp.parse("HTTP/1.1 620 Server Standby\nhost-type:PS5\nhost-name:X\n")?.standby)
        assertNull(Ddp.parse("HTTP/1.1 200 Ok\nhost-type:PS4\nhost-name:Old\n"))
        assertNull(Ddp.parse("garbage"))
    }

    @Test
    fun loaderRejectionDetected() {
        assertTrue(Loader.rejected("[elfldr.elf] Error reading ELF payload\n\r"))
        assertTrue(Loader.rejected("[elfldr.elf] Unknown payload format"))
        assertFalse(Loader.rejected("[ps5-tools] listening on port 8090"))
        assertFalse(Loader.rejected(""))
    }

    @Test
    fun probeStates() {
        val info = DiscoverInfo(app = "ps5-tools", version = "0.1.0", name = "PS5")
        assertEquals(LanState.RUNNING, LanConsole.probed("1.2.3.4", true, info, "0.1.0")?.state)
        assertEquals(LanState.OUTDATED, LanConsole.probed("1.2.3.4", true, info, "0.2.0")?.state)
        assertEquals(LanState.LOADER, LanConsole.probed("1.2.3.4", true, null, "0.1.0")?.state)
        assertNull(LanConsole.probed("1.2.3.4", false, null, "0.1.0"))
    }

    @Test
    fun discoveryNameNeverDowngradesProbe() {
        val probed = LanConsole("1.2.3.4", state = LanState.LOADER)
        val merged = probed.merge(LanConsole("1.2.3.4", name = "Den"))
        assertEquals(LanState.LOADER, merged.state)
        assertEquals("Den", merged.label)
        assertEquals(LanState.NO_LOADER, LanConsole("1.2.3.4", name = "Den").shownState)
        assertEquals(LanState.LOADER, LanConsole("1.2.3.4", name = "Den").merge(probed).state)
    }

    @Test
    fun payloadManagerCanInstall() {
        val pm = LanConsole.probed("1.2.3.4", false, null, "0.1.0", "0.6.5")
        assertEquals(LanState.LOADER, pm?.state)
        assertTrue(pm!!.viaPldmgr)
        assertTrue(LanConsole.probed("1.2.3.4", true, null, "0.1.0", "0.6.5")!!.viaPldmgr)
        assertFalse(LanConsole.probed("1.2.3.4", true, null, "0.1.0", null)!!.viaPldmgr)
        assertEquals("0.6.5", LanConsole("1.2.3.4", name = "Den").merge(pm).pldmgr)
    }

    @Test
    fun payloadManagerReplies() {
        assertEquals("0.6.5", PayloadManager.parseInfo("""{"ok":true,"version":"0.6.5","api":1,"enabled":false}"""))
        assertNull(PayloadManager.parseInfo("""{"ok":false}"""))
        assertNull(PayloadManager.parseInfo("<html>"))
        assertEquals("0.5.2", PayloadManager.parseVersionText("0.5.2\n"))
        assertNull(PayloadManager.parseVersionText("<!doctype html>"))
        val list = """{"self":{"id":"pldmgr"},"items":[{"slot":"repo/ftpsrv@1","kind":"repo","filename":"ps5-tools.elf"},
            {"slot":"local/ps5-tools.elf","kind":"local","filename":"ps5-tools.elf"}],"usb":[]}"""
        assertEquals("local/ps5-tools.elf", PayloadManager.findSlot(list, "ps5-tools.elf"))
        assertNull(PayloadManager.findSlot(list, "other.elf"))
    }
}
