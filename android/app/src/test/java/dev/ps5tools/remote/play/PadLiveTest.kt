package dev.ps5tools.remote.play

import androidx.compose.ui.input.pointer.PointerId
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class PadLiveTest {
    @Test
    fun clearingLetsGoOfEverything() {
        val live = PadLive()
        live.held += listOf(PadButton.CROSS, PadButton.L2, PadButton.UP)
        live.owners[PointerId(1)] = PadPart.FACE
        live.gear = true
        live.sticks.getValue(PadPart.LS).apply {
            owner = PointerId(2)
            click = true
            kx = 0.7f
            ky = -0.4f
        }
        assertNotEquals(PadState(), state(live))
        live.clear()
        assertEquals(PadState(), state(live))
        assertTrue(live.owners.isEmpty())
        assertFalse(live.gear)
        assertFalse(live.sticks.getValue(PadPart.LS).touching)
        assertEquals(NativePad(), PadInput.combine(state(live), HardPad()))
    }
}
