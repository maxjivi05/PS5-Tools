package dev.ps5tools.remote.data

import dev.ps5tools.remote.BuildConfig
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class JailbreakTest {
    @Test
    fun rangeComesFromTheLauncher() {
        assertEquals(listOf(300, 1360, 1410), listOf(BuildConfig.JAILBREAK_MIN, BuildConfig.JAILBREAK_MAX, BuildConfig.JAILBREAK_KNOWN_MAX))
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
        assertEquals(Jailbreak.READY, Firmware.jailbreak(300, true))
        assertEquals(Jailbreak.READY, Firmware.jailbreak(1360, true))
        assertEquals(Jailbreak.MANUAL, Firmware.jailbreak(1400, true))
        assertEquals(Jailbreak.FIRST_TIME, Firmware.jailbreak(1320, false))
        for (none in listOf(null, 250, 1420)) assertEquals(Jailbreak.NONE, Firmware.jailbreak(none, true))
    }
}
