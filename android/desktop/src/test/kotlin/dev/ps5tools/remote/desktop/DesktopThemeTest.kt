package dev.ps5tools.remote.desktop

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class DesktopThemeTest {
    @Test
    fun readsThePortalAnswer() {
        assertTrue(DesktopTheme.isDark("(<<uint32 1>>,)"))
        assertFalse(DesktopTheme.isDark("(<<uint32 2>>,)"))
        assertFalse(DesktopTheme.isDark("(<<uint32 0>>,)"))
        assertFalse(DesktopTheme.isDark(""))
    }
}
