package dev.ps5tools.remote

import dev.ps5tools.remote.play.FeedbackMix
import dev.ps5tools.remote.play.Rumble
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class FeedbackMixTest {
    @Test
    fun rumbleAndHapticsMixPerSide() {
        assertEquals(Rumble(200, 90), FeedbackMix.mix(intArrayOf(200, 10, 40, 90)))
        assertEquals(Rumble(255, 0), FeedbackMix.mix(intArrayOf(300, -5, 0, 0)))
        assertTrue(FeedbackMix.mix(IntArray(4)).off)
    }

    @Test
    fun updatesAreThrottledUntilTheyMatter() {
        val on = Rumble(100, 100)
        assertTrue(FeedbackMix.due(Rumble(), on, 0))
        assertFalse(FeedbackMix.due(Rumble(), Rumble(), 500))
        assertTrue(FeedbackMix.due(on, Rumble(), 0))
        assertFalse(FeedbackMix.due(on, Rumble(104, 97), 10))
        assertTrue(FeedbackMix.due(on, Rumble(100, 108), 10))
        assertTrue(FeedbackMix.due(on, on, FeedbackMix.REFRESH_MS))
    }

    @Test
    fun amplitudeFallsBackToOnOffWithoutControl() {
        assertEquals(0, FeedbackMix.amplitude(0, true))
        assertEquals(1, FeedbackMix.amplitude(1, true))
        assertEquals(255, FeedbackMix.amplitude(400, true))
        assertEquals(0, FeedbackMix.amplitude(FeedbackMix.ON_OFF_THRESHOLD - 1, false))
        assertEquals(-1, FeedbackMix.amplitude(FeedbackMix.ON_OFF_THRESHOLD, false))
    }

    @Test
    fun onlyUsbDualSenseModelsMatch() {
        assertTrue(FeedbackMix.isDualSense(0x054c, 0x0ce6))
        assertTrue(FeedbackMix.isDualSense(0x054c, 0x0df2))
        assertFalse(FeedbackMix.isDualSense(0x054c, 0x09cc))
        assertFalse(FeedbackMix.isDualSense(0x045e, 0x0ce6))
    }

    @Test
    fun triggerReportPlacesRightThenLeftEffects() {
        val t = ByteArray(FeedbackMix.TRIGGER_BYTES) { (it + 1).toByte() }
        val r = FeedbackMix.triggerReport(t)
        assertEquals(FeedbackMix.REPORT_SIZE, r.size)
        assertEquals(0x02.toByte(), r[0])
        assertEquals(0x0c.toByte(), r[1])
        assertEquals(0x40.toByte(), r[2])
        assertEquals(0.toByte(), r[3])
        assertEquals(t[1], r[11])
        assertArrayEquals(t.copyOfRange(12, 22), r.copyOfRange(12, 22))
        assertEquals(t[0], r[22])
        assertArrayEquals(t.copyOfRange(2, 12), r.copyOfRange(23, 33))
        assertTrue(r.copyOfRange(33, 48).all { it == 0.toByte() })
    }

    @Test
    fun clearingResetsBothTriggersToOff() {
        val r = FeedbackMix.triggerReport(FeedbackMix.clearTriggers())
        assertEquals(0x05.toByte(), r[11])
        assertEquals(0x05.toByte(), r[22])
        assertTrue(r.copyOfRange(12, 22).all { it == 0.toByte() })
        assertTrue(r.copyOfRange(23, 33).all { it == 0.toByte() })
    }
}
