package dev.ps5tools.remote.data

import java.io.ByteArrayOutputStream
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class HttpSaveTest {
    @Test
    fun savesTheBodyWithTheGivenHeaders() = runBlocking {
        FakeConsole { _, _, headers -> if (headers["cookie"] == "a=b") 200 to "content" else 401 to "" }.use { console ->
            val out = ByteArrayOutputStream()
            val url = "http://127.0.0.1:${console.port}/api/fs/download?path=x"
            assertTrue(Http.save(url, 2_000, mapOf("Cookie" to "a=b")) { out })
            assertEquals("content", out.toString())
            assertFalse(Http.save(url, 2_000, emptyMap()) { out })
            assertFalse(Http.save(url, 2_000, mapOf("Cookie" to "a=b")) { null })
        }
    }
}
