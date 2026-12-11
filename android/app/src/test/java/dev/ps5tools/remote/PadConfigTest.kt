package dev.ps5tools.remote

import dev.ps5tools.remote.data.appJson
import dev.ps5tools.remote.play.PadBox
import dev.ps5tools.remote.play.PadConfig
import dev.ps5tools.remote.play.PadPart
import dev.ps5tools.remote.play.StickMode
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class PadConfigTest {
    @Test
    fun airTriggersHideOnlyTheAnalogueTriggers() {
        val air = PadConfig(airTriggers = true)
        assertFalse(air.shown(PadPart.L2))
        assertFalse(air.shown(PadPart.R2))
        PadPart.entries.filter { it != PadPart.L2 && it != PadPart.R2 }.forEach { assertTrue(it.name, air.shown(it)) }
        PadPart.entries.forEach { assertTrue(it.name, PadConfig().shown(it)) }
    }

    @Test
    fun shoulderPlacementIsKeptPerTriggerMode() {
        val box = PadBox(.1f, .1f, .1f, .05f)
        val normal = PadConfig().with(PadPart.L1, box)
        val air = normal.copy(airTriggers = true)
        assertNotEquals(normal.key(PadPart.L1), air.key(PadPart.L1))
        assertEquals(null, air.boxes[air.key(PadPart.L1)])
        assertEquals(box, air.copy(airTriggers = false).boxes[normal.key(PadPart.L1)])
        assertEquals(normal.key(PadPart.FACE), air.key(PadPart.FACE))
    }

    @Test
    fun resetKeepsTriggerAndStickChoices() {
        val config = PadConfig(airTriggers = true, sticks = StickMode.HIDDEN).with(PadPart.DPAD, PadBox(0f, 0f, .2f, .2f)).resetLayout()
        assertTrue(config.boxes.isEmpty())
        assertTrue(config.airTriggers)
        assertEquals(StickMode.HIDDEN, config.sticks)
    }

    @Test
    fun configSurvivesStorage() {
        val config = PadConfig(airTriggers = true, sticks = StickMode.FIXED).with(PadPart.RS, PadBox(.6f, .5f, .12f, .2f))
        assertEquals(config, appJson.decodeFromString(PadConfig.serializer(), appJson.encodeToString(PadConfig.serializer(), config)))
        assertEquals(StickMode.ADAPTIVE, appJson.decodeFromString(PadConfig.serializer(), "{}").sticks)
    }
}
