package dev.ps5tools.remote.data

import dev.ps5tools.remote.ui.HomeList
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class JailbreakTest {
    @Test
    fun rangeComesFromTheLauncher() {
        assertEquals(JailbreakRange(300, 1360, 1440), HomeList.jailbreakRange)
    }

    @Test
    fun firmwareIsReadFromDiscovery() {
        val reply = Ddp.parse("HTTP/1.1 620 Server Standby\nhost-type:PS5\nhost-name:Den\nsystem-version:13200006\n")
        assertEquals(DdpReply("Den", true, 1320), reply)
        assertEquals(960, Firmware.parse("09600004"))
        for (bad in listOf(null, "", "1320", "13.20.00", "00000000")) assertNull(Firmware.parse(bad))
    }

    @Test
    fun onlyPairedConsolesInRangeAreAutomatic() {
        val range = JailbreakRange(300, 1360, 1410)
        assertEquals(Jailbreak.READY, range.offer(300, true))
        assertEquals(Jailbreak.READY, range.offer(1360, true))
        assertEquals(Jailbreak.MANUAL, range.offer(1400, true))
        assertEquals(Jailbreak.FIRST_TIME, range.offer(1320, false))
        for (none in listOf(null, 250, 1420)) assertEquals(Jailbreak.NONE, range.offer(none, true))
    }
}
