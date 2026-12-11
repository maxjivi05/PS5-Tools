package dev.ps5tools.remote

import dev.ps5tools.remote.play.AirAction
import dev.ps5tools.remote.play.AirRate
import dev.ps5tools.remote.play.AirSetup
import dev.ps5tools.remote.play.AirTrigger
import dev.ps5tools.remote.play.AirTriggerInput
import dev.ps5tools.remote.play.HardPad
import dev.ps5tools.remote.play.NativeButton
import dev.ps5tools.remote.play.PadButton
import dev.ps5tools.remote.play.PadConfig
import dev.ps5tools.remote.play.PadInput
import dev.ps5tools.remote.play.PadState
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class AirTriggerInputTest {
    private val timers = mutableListOf<Pair<Runnable, Long>>()
    private var bits = 0
    private val input = AirTriggerInput({ r, ms -> timers += r to ms }, { r -> timers.removeAll { it.first === r } }) { bits = it }

    private fun sent() = PadInput.combine(PadState(), HardPad(air = bits))

    private fun tick() {
        val (r, _) = timers.removeAt(0)
        r.run()
    }

    @Test
    fun defaultsSendFullL2AndR2() {
        input.configure(PadConfig(airTriggers = true))
        input.onKey(AirTrigger.LEFT, true)
        assertEquals(255, sent().l2)
        assertEquals(0, sent().r2)
        input.onKey(AirTrigger.RIGHT, true)
        assertEquals(255, sent().r2)
        input.onKey(AirTrigger.LEFT, false)
        input.onKey(AirTrigger.RIGHT, false)
        assertEquals(0, sent().l2)
        assertEquals(0, sent().r2)
        assertEquals(0, sent().buttons)
    }

    @Test
    fun aTriggerCanPressAnyButton() {
        input.configure(PadConfig(airTriggers = true, airRight = AirSetup(PadButton.CROSS)))
        input.onKey(AirTrigger.RIGHT, true)
        assertEquals(NativeButton.CROSS, sent().buttons)
        assertEquals(0, sent().r2)
    }

    @Test
    fun longPressLatchesUntilTheNextTouch() {
        input.configure(PadConfig(airTriggers = true, airLeft = AirSetup(PadButton.L2, AirAction.LATCH)))
        input.onKey(AirTrigger.LEFT, true)
        input.onKey(AirTrigger.LEFT, false)
        assertEquals(255, sent().l2)
        input.onKey(AirTrigger.LEFT, true)
        assertEquals(0, sent().l2)
        input.onKey(AirTrigger.LEFT, false)
        assertEquals(0, sent().l2)
    }

    @Test
    fun rapidFireTogglesAtTheChosenRateAndStopsOnRelease() {
        input.configure(PadConfig(airTriggers = true, airRight = AirSetup(PadButton.R2, AirAction.RAPID, AirRate.HIGH)))
        input.onKey(AirTrigger.RIGHT, true)
        assertEquals(255, sent().r2)
        assertEquals(50L, timers.single().second)
        tick()
        assertEquals(0, sent().r2)
        tick()
        assertEquals(255, sent().r2)
        input.onKey(AirTrigger.RIGHT, false)
        assertEquals(0, sent().r2)
        assertEquals(emptyList<Pair<Runnable, Long>>(), timers)
    }

    @Test
    fun repeatedDownsAndTurningOffRelease() {
        input.configure(PadConfig(airTriggers = true))
        input.onKey(AirTrigger.LEFT, true)
        assertEquals(false, input.onKey(AirTrigger.LEFT, true))
        input.configure(PadConfig(airTriggers = false))
        assertEquals(0, sent().l2)
        assertNull(timers.firstOrNull())
    }
}
