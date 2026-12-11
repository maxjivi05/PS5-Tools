package dev.ps5tools.remote

import dev.ps5tools.remote.play.HardPad
import dev.ps5tools.remote.play.NativeButton
import dev.ps5tools.remote.play.PadButton
import dev.ps5tools.remote.play.PadInput
import dev.ps5tools.remote.play.PadState
import dev.ps5tools.remote.ui.PlayViewModel
import org.junit.Assert.assertEquals
import org.junit.Test

class PadInputTest {
    @Test
    fun touchButtonsMapToTheNativeLayout() {
        val p = PadState(buttons = PadButton.CROSS.bit or PadButton.L3.bit or PadButton.OPTIONS.bit or PadButton.PS.bit)
        assertEquals(NativeButton.CROSS or NativeButton.L3 or NativeButton.OPTIONS or NativeButton.PS, PadInput.touchBits(p))
    }

    @Test
    fun triggersComeFromButtonsOrAxes() {
        val pad = PadInput.combine(PadState(buttons = PadButton.L2.bit), HardPad(r2 = 0.5f))
        assertEquals(255, pad.l2)
        assertEquals(128, pad.r2)
        assertEquals(0, pad.buttons)
    }

    @Test
    fun sticksUseTheStrongerSourceWithADeadZone() {
        val pad = PadInput.combine(PadState(lx = 0.2f), HardPad(lx = -0.9f, ry = 0.05f, rx = 1.4f))
        assertEquals(-29490, pad.lx)
        assertEquals(0, pad.ry)
        assertEquals(32767, pad.rx)
    }

    @Test
    fun hatBecomesDpad() {
        val pad = PadInput.combine(PadState(), HardPad(hatX = 1f, hatY = -1f))
        assertEquals(NativeButton.RIGHT or NativeButton.UP, pad.buttons)
    }

    @Test
    fun failureReasons() {
        assertEquals(R.string.pair_in_use, PlayViewModel.failureOf("80108b10"))
        assertEquals(R.string.play_decoder, PlayViewModel.failureOf("decoder"))
        assertEquals(R.string.play_failed, PlayViewModel.failureOf("takion"))
        assertEquals(R.string.play_failed, PlayViewModel.failureOf(null))
    }
}
