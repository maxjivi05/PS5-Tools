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
            assertEquals(it, JobPhase.RUNNING, Orbit.phase(it))
        }
        assertEquals(JobPhase.WAITING, Orbit.phase("queued"))
        assertEquals(JobPhase.WAITING, Orbit.phase("retrying"))
        assertEquals(JobPhase.PAUSED, Orbit.phase("paused"))
        assertEquals(JobPhase.DONE, Orbit.phase("complete"))
        assertEquals(JobPhase.FAILED, Orbit.phase("error"))
        assertEquals(JobPhase.CANCELLED, Orbit.phase("cancelled"))
        assertEquals(JobPhase.PAUSED, Orbit.phase("something-new"))
        assertFalse(JobPhase.PAUSED.keepsAlive)
        assertTrue(JobPhase.WAITING.keepsAlive)
        assertTrue(JobPhase.CANCELLED.finished)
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
        val live = jobs[0].live()
        assertEquals(1073741824L, live.received)
        assertEquals(32212254720L, live.total)
        assertEquals(12582912L, live.rate)
        assertEquals(3, live.percent)
        assertEquals(NoticeKind.DOWNLOADS, live.action.kind)
        assertTrue(live.orbit)
        assertEquals("other.pkg", jobs[1].name)
        assertEquals(JobPhase.FAILED, jobs[1].phase)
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
    fun onlyDownloadingCountsBytes() {
        val job = OrbitJob(id = "a", status = "verifying", received = 100.0, total = 100.0, speed = 5.0)
        assertNull(job.live().percent)
        assertEquals(0L, job.live().rate)
        assertEquals(99, job.copy(status = "downloading").live().percent)
        assertEquals(0L, job.copy(status = "paused").live().rate)
        assertEquals(100L, job.copy(status = "complete").live().total)
    }
}
