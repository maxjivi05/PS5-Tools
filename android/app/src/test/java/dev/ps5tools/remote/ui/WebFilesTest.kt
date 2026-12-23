package dev.ps5tools.remote.ui

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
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
}
