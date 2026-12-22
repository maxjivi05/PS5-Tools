package dev.ps5tools.remote.play

import dev.ps5tools.remote.play.Frames.button
import dev.ps5tools.remote.play.Frames.fill
import dev.ps5tools.remote.play.Frames.icon
import dev.ps5tools.remote.play.Frames.noise
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class ScreenMatchTest {
    private val match = ScreenMatch(Frames.icon)

    private fun row(selected: Int, tiles: Int = 6, mine: Int = -1): Picture {
        val p = Frames.blank()
        for (i in 0 until tiles) {
            val at = i - selected
            val left = if (at <= 0) 115 + at * 76 else 239 + (at - 1) * 76
            val size = if (at == 0) 112 else 70
            if (left < 0 || left + size > p.width) continue
            if (i == mine) p.icon(left, 84, size) else p.fill(left, 84, left + size, 84 + size) { x, y -> if ((x * (i + 2) / size + y * (i + 1) / size) % 2 == 0) 0xd04020 + i * 0x1030 else 0x20a040 }
        }
        return p
    }

    @Test
    fun ourTileIsFoundInTheSelectedSlot() {
        assertTrue(match.read(row(selected = 2, mine = 2)).tile)
    }

    @Test
    fun focusFrameSmallShiftAndCompressionAreTolerated() {
        val framed = Frames.blank().fill(111, 80, 231, 200) { _, _ -> 0xc0c4cc }.icon(115, 84, 112).noise(14)
        assertTrue(match.read(framed).tile)
        assertTrue(match.read(Frames.blank().icon(118, 81, 112)).tile)
    }

    @Test
    fun ourTileBesideTheSlotOrAnotherPictureInItIsNoMatch() {
        val beside = match.read(row(selected = 1, mine = 2))
        assertFalse(beside.tile)
        assertFalse(match.read(row(selected = 1)).tile)
        assertFalse(match.read(Frames.blank()).tile)
        assertFalse(match.read(Frames.blank(color = 0xffffff)).tile)
    }

    @Test
    fun launcherNeedsBothTheIconAndTheBlueButton() {
        assertTrue(match.read(Frames.blank().icon(597, 264, 86).button()).ready)
        assertFalse(match.read(Frames.blank().icon(597, 264, 86)).ready)
        assertFalse(match.read(Frames.blank().button()).ready)
        assertFalse(match.read(Frames.blank().icon(597, 264, 86).button(color = 0x14507c)).ready)
        assertFalse(match.read(Frames.blank().icon(597, 264, 86).button(left = 565)).ready)
    }

    @Test
    fun otherFrameSizesAreScaled() {
        assertTrue(match.read(Frames.blank(1920, 1080).icon(172, 126, 168)).tile)
        assertTrue(match.read(Frames.blank(960, 540).icon(86, 63, 84)).tile)
    }

    @Test
    fun aRowIsTheSameUntilItMoves() {
        val still = match.read(row(selected = 1))
        assertTrue(still.sameRow(match.read(row(selected = 1).noise(6))))
        assertFalse(still.sameRow(match.read(row(selected = 2))))
    }

    @Test
    fun videoRangeColoursBecomeRgb() {
        fun pixel(y: Int, u: Int, v: Int): List<Int> {
            val c = YuvPicture.of(
                2, 2, 2, 2,
                YuvPlane(ByteArray(32) { y.toByte() }, 8, 1), YuvPlane(ByteArray(16) { u.toByte() }, 8, 2), YuvPlane(ByteArray(16) { v.toByte() }, 8, 2),
            ).rgb.toSet().single()
            return listOf(c shr 16 and 0xff, c shr 8 and 0xff, c and 0xff)
        }
        assertEquals(listOf(0, 0, 0), pixel(16, 128, 128))
        assertEquals(listOf(255, 255, 255), pixel(235, 128, 128))
        val (r, g, b) = pixel(133, 183, 76)
        assertTrue("$r $g $b", r in 30..50 && g in 140..170 && b in 240..255)
    }
}
