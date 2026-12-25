package dev.ps5tools.remote.ui

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class WebFilesTest {
    @Test
    fun extensionsAndNothingMeanAnyFile() {
        assertArrayEquals(arrayOf("*/*"), WebFiles.types(null))
        assertArrayEquals(arrayOf("*/*"), WebFiles.types(arrayOf("")))
        assertArrayEquals(arrayOf("*/*"), WebFiles.types(arrayOf("image/png", ".dll")))
        assertArrayEquals(arrayOf("image/png"), WebFiles.types(arrayOf("image/png")))
    }

    @Test
    fun nameComesFromTheHeader() {
        assertEquals("save data.bin", WebFiles.name("""attachment; filename="save data.bin""""))
        assertEquals("eboot", WebFiles.name("""attachment; filename="eboot""""))
        assertNull(WebFiles.name("attachment"))
        assertNull(WebFiles.name(null))
    }

    @Test
    fun onlyDebugExportsCanBeShared() {
        assertTrue(WebFiles.shareable("/api/debug/export"))
        assertTrue(WebFiles.shareable("/api/debug/export?id=3"))
        listOf("", "/api/fs/download?path=x", "http://example.com/api/debug/export", "//example.com/api/debug/export", "/api/debug/export/../../fs/download", "/api/debug/export x").forEach {
            assertFalse(it, WebFiles.shareable(it))
        }
    }

    @Test
    fun sharedNamesAreSafe() {
        assertEquals("ps5-tools-logs-1.4.0.zip", WebFiles.shareName("""attachment; filename="ps5-tools-logs-1.4.0.zip""""))
        assertEquals("etc_passwd.zip", WebFiles.shareName("""attachment; filename="../../etc/passwd""""))
        assertEquals("ps5-tools-logs.zip", WebFiles.shareName(null))
        assertEquals("ps5-tools-logs.zip", WebFiles.shareName("""attachment; filename="..zip""""))
    }
}
