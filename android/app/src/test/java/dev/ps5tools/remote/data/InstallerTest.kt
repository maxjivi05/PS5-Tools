package dev.ps5tools.remote.data

import kotlinx.coroutines.runBlocking
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.booleanOrNull
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class InstallerTest {
    private fun obj(s: String) = appJson.parseToJsonElement(s) as JsonObject

    @Test
    fun tileMissingOrOldPayloadIsUnsupported() {
        assertEquals(Installer.TileState.UNSUPPORTED, Installer.tileState(404, null))
        assertEquals(Installer.TileState.UNSUPPORTED, Installer.tileState(null, null))
        assertEquals(Installer.TileState.UNSUPPORTED, Installer.tileState(200, obj("""{"supported":false}""")))
        assertEquals(Installer.TileState.UNSUPPORTED, Installer.tileState(500, obj("""{"supported":true}""")))
    }

    @Test
    fun tileCurrentSkipsInstall() {
        val body = obj("""{"supported":true,"installed":true,"current":true,"title_id":"PSTL00001"}""")
        assertEquals(Installer.TileState.CURRENT, Installer.tileState(200, body))
    }

    @Test
    fun tileStaleOrAbsentNeedsInstall() {
        assertEquals(Installer.TileState.NEEDED, Installer.tileState(200, obj("""{"supported":true,"installed":false,"current":false}""")))
        assertEquals(Installer.TileState.NEEDED, Installer.tileState(200, obj("""{"supported":true,"installed":true,"current":false}""")))
    }

    @Test
    fun jobOutcomes() {
        val tile = { p: kotlinx.serialization.json.JsonPrimitive -> p.booleanOrNull == true }
        assertNull(Installer.jobOutcome(obj("""{"state":"running"}"""), "installed", tile))
        assertNull(Installer.jobOutcome(null, "installed", tile))
        assertEquals(true, Installer.jobOutcome(obj("""{"state":"done","result":{"installed":true}}"""), "installed", tile))
        assertEquals(false, Installer.jobOutcome(obj("""{"state":"done","result":{"installed":false}}"""), "installed", tile))
        assertEquals(false, Installer.jobOutcome(obj("""{"state":"done","result":{}}"""), "installed", tile))
        assertEquals(false, Installer.jobOutcome(obj("""{"state":"failed"}"""), "installed", tile))
        val added = { p: kotlinx.serialization.json.JsonPrimitive -> p.booleanOrNull != null }
        assertEquals(true, Installer.jobOutcome(obj("""{"state":"done","result":{"added":false}}"""), "added", added))
    }

    @Test
    fun updatingThroughAMappedPortStaysOnThatPort() = runBlocking {
        var version = "1.0.0"
        FakeConsole { _, path, _ ->
            when {
                path == "/api/discover" -> 200 to """{"app":"ps5-tools","version":"$version","http_port":1}"""
                path == "/api/system/restart" -> {
                    version = "2.0.0"
                    200 to "{}"
                }
                path == "/api/autoload/self" -> 200 to """{"job":1}"""
                path.startsWith("/api/jobs") -> 200 to """{"state":"done","result":{"added":true}}"""
                path == Installer.TILE_PATH -> 200 to """{"supported":true,"installed":true,"current":true}"""
                else -> 200 to "{}"
            }
        }.use { console ->
            val bundle = PayloadBundle("2.0.0", listOf(PayloadBundle.EBOOT to ByteArray(4)))
            val running = DiscoverInfo(app = "ps5-tools", version = "1.0.0", httpPort = console.port)
            val result = Installer.install("127.0.0.1", bundle, running, viaPldmgr = false) {}
            assertEquals(InstallResult.Done(DiscoverInfo(app = "ps5-tools", version = "2.0.0", httpPort = 1), autoload = true), result)
        }
    }
}
