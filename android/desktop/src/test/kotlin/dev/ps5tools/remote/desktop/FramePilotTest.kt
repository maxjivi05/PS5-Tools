package dev.ps5tools.remote.desktop

import dev.ps5tools.remote.data.RemotePlay
import dev.ps5tools.remote.data.RpKeys
import dev.ps5tools.remote.play.FramePilot
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Test

class FramePilotTest {
    private fun pilot(keys: RpKeys) = FramePilot("127.0.0.1", 9, keys, Resources.open("icon.png").use { it.readBytes() }) {}

    @Test
    fun nativeCodeAnswersWithoutAConsole() = runBlocking {
        val good = RpKeys("0".repeat(32), "1".repeat(32))
        val pilot = pilot(good)
        assertEquals("bad_key", pilot(RpKeys("zz", "zz")).connect())
        val reason = pilot.connect()
        assertNotNull(reason)
        assertFalse(reason == "bad_key" || reason == "decoder")
        assertNull(pilot.screen())
        assertFalse(pilot.rest())
        assertFalse(RemotePlay.wake("127.0.0.1", RpKeys("zz", "zz")))
        pilot.press(1, 1)
        pilot.disconnect()
    }
}
