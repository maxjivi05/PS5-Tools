package dev.ps5tools.remote.data

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class VersionsTest {
    @Test
    fun onlyNewerVersionsAreUpdates() {
        assertTrue(Versions.newer("0.1.11", "0.1.10"))
        assertTrue(Versions.newer("0.2.0", "0.1.99"))
        assertTrue(Versions.newer("1.0", "0.9.9"))
        assertTrue(Versions.newer("0.1.12", ""))
        assertFalse(Versions.newer("0.1.10", "0.1.11"))
        assertFalse(Versions.newer("0.1.11", "0.1.11"))
        assertFalse(Versions.newer("0.1.11", "v0.1.11"))
        assertFalse(Versions.newer("0.1", "0.1.0"))
        assertFalse(Versions.newer(null, "0.1.0"))
        assertFalse(Versions.newer("abc", "0.1.0"))
    }
}
