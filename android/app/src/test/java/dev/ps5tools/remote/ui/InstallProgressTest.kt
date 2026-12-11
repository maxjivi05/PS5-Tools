package dev.ps5tools.remote.ui

import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.InstallStep
import dev.ps5tools.remote.data.LanConsole
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class InstallProgressTest {
    @Test
    fun fractionGrowsWithEveryStep() {
        val values = InstallStep.entries.map { installFraction(it, InstallPhase.RUNNING) }
        assertTrue(values.zipWithNext().all { (a, b) -> b > a })
        assertTrue(values.last() < 1f)
        assertEquals(1f, installFraction(InstallStep.TILE, InstallPhase.DONE))
    }

    @Test
    fun tileIsLastStep() {
        assertEquals(InstallStep.TILE, InstallStep.entries.last())
    }

    @Test
    fun noteCoversMissedExtras() {
        val row = NetworkRow(LanConsole("10.0.0.2"))
        assertNull(row.note)
        assertEquals(R.string.install_autoload_missed, row.copy(autoloadMissed = true).note)
        assertEquals(R.string.install_tile_missed, row.copy(tileMissed = true).note)
        assertEquals(R.string.install_both_missed, row.copy(autoloadMissed = true, tileMissed = true).note)
    }
}
