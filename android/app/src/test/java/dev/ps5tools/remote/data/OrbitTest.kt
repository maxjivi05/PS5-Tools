package dev.ps5tools.remote.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class OrbitTest {
    private val token = "0123456789abcdef".repeat(4)

    @Test
    fun phasesFollowOrbitStatuses() {
        listOf("downloading", "verifying", "inspecting", "extracting", "waiting-extraction").forEach {
            assertEquals(it, OrbitPhase.RUNNING, Orbit.phase(it))
        }
        assertEquals(OrbitPhase.WAITING, Orbit.phase("queued"))
        assertEquals(OrbitPhase.WAITING, Orbit.phase("retrying"))
        assertEquals(OrbitPhase.PAUSED, Orbit.phase("paused"))
        assertEquals(OrbitPhase.DONE, Orbit.phase("complete"))
        assertEquals(OrbitPhase.FAILED, Orbit.phase("error"))
        assertEquals(OrbitPhase.CANCELLED, Orbit.phase("cancelled"))
        assertEquals(OrbitPhase.PAUSED, Orbit.phase("something-new"))
        assertFalse(OrbitPhase.PAUSED.keepsAlive)
        assertTrue(OrbitPhase.WAITING.keepsAlive)
        assertTrue(OrbitPhase.CANCELLED.finished)
    }

    @Test
    fun parsesOrbitDownloadList() {
        val body = """
            [{"id":"a1","releaseId":"r","storageId":"internal","filename":"game.pkg","status":"downloading",
              "error":"","removalError":"","removingFiles":false,"received":1073741824,"total":32212254720,
              "speed":12582912.5,"retryAt":0,"order":1,"title":"Some Game","autoInstall":true,"installAfter":"",
              "titleId":"PPSA01234","format":"pkg","requirements":null},
             {"id":"","status":"queued"},
             {"id":"b2","filename":"other.pkg","status":"error","error":"Link expired","received":0,"total":0,"speed":0}]
        """.trimIndent()
        val jobs = Orbit.parseJobs(body)!!
        assertEquals(listOf("a1", "b2"), jobs.map { it.id })
        assertEquals("Some Game", jobs[0].name)
        assertEquals(1073741824L, jobs[0].receivedBytes)
        assertEquals(32212254720L, jobs[0].totalBytes)
        assertEquals(12582912L, jobs[0].bytesPerSecond)
        assertEquals("other.pkg", jobs[1].name)
        assertEquals(OrbitPhase.FAILED, jobs[1].phase)
        assertNull(Orbit.parseJobs("{\"error\":\"Pair this device first.\"}"))
        assertNull(Orbit.parseJobs("not json"))
    }

    @Test
    fun readsTokenFromScriptResult() {
        assertEquals(token, Orbit.tokenFromScript("\"$token\""))
        assertNull(Orbit.tokenFromScript("null"))
        assertNull(Orbit.tokenFromScript(null))
        assertNull(Orbit.tokenFromScript("\"short\""))
        assertNull(Orbit.tokenFromScript("\"${token.dropLast(1)}z\""))
        assertNull(Orbit.tokenFromScript("{\"a\":1}"))
        assertTrue(Orbit.isToken(token.uppercase()))
    }

    @Test
    fun permilleIsClamped() {
        assertEquals(0, Orbit.permille(5, 0))
        assertEquals(500, Orbit.permille(50, 100))
        assertEquals(1000, Orbit.permille(150, 100))
        assertEquals(0, Orbit.permille(-5, 100))
        assertEquals(333, Orbit.permille(32212254720L / 3, 32212254720L))
    }
}
