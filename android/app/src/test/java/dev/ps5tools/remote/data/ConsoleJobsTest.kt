package dev.ps5tools.remote.data

import dev.ps5tools.remote.R
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class ConsoleJobsTest {
    private val install = """{"id":12,"type":"games.install","state":"running","pct":45,"msg":"job.pkg_installing","detail":"Peppa Pig","error":"","created":100,"finished":0,"done":450,"total":1000,"rate":50}"""

    @Test
    fun typesFollowTheirSwitch() {
        val kinds = mapOf(
            NoticeKind.DOWNLOADS to listOf("payloads.update", "payloads.add"),
            NoticeKind.TRANSFERS to listOf("games.install", "games.store", "games.fetch", "fs.copy", "fs.move", "fs.extract", "fs.compress"),
            NoticeKind.SAVES to listOf("backup", "restore"),
        )
        kinds.forEach { (kind, types) -> types.forEach { assertEquals(it, kind, JobAction.of(it)?.kind) } }
        listOf("games.scan", "games.uninstall", "fs.delete", "cloud.list", "payloads.load", "payloads.check", "").forEach { assertNull(it, JobAction.of(it)) }
    }

    @Test
    fun readsTheJobList() {
        val jobs = ConsoleJobs.parse("""[$install,{"id":13,"type":"games.scan","state":"running"},{"id":14,"type":"fs.copy","state":"running","pct":20,"detail":"a"}]""")!!
        assertEquals(listOf("Peppa Pig", "a"), jobs.map { it.name })
        assertEquals(45, jobs[0].percent)
        assertEquals(11L, jobs[0].secondsLeft)
        assertEquals(20, jobs[1].percent)
        assertNull(jobs[1].secondsLeft)
        assertNull(ConsoleJobs.parse("""{"error":"error.login_required"}"""))
    }

    @Test
    fun checkingACopyIsNotCalledMoving() {
        val job = ConsoleJob(id = 1, type = "games.store", state = "running", msg = "job.move_copying", detail = "Peppa Pig")
        assertEquals(JobAction.STORE.label, ConsoleJobs.live(job)!!.label)
        assertEquals(R.string.orbit_status_verifying, ConsoleJobs.live(job.copy(msg = "job.move_checking"))!!.label)
    }

    @Test
    fun scanningBackupsWaitAndHideTheUserName() {
        val job = ConsoleJob(id = 1, type = "backup", state = "running", msg = "job.scanning", detail = "Player")
        val scanning = ConsoleJobs.live(job)!!
        assertTrue(scanning.preparing)
        assertEquals("", scanning.name)
        val uploading = ConsoleJobs.live(job.copy(msg = "job.uploading", detail = "Some Game"))!!
        assertFalse(uploading.preparing)
        assertEquals("Some Game", uploading.name)
        assertEquals("", ConsoleJobs.live(job.copy(state = "done", msg = "job.uploading", detail = "Some Game"))!!.name)
    }

    @Test
    fun unknownErrorsHaveNoReason() {
        val job = ConsoleJob(id = 1, type = "games.install", state = "failed", error = "error.pkg_firmware")
        assertEquals(R.string.reason_firmware, ConsoleJobs.live(job)!!.reason)
        assertNull(ConsoleJobs.live(job.copy(error = "error.other"))!!.reason)
    }

    @Test
    fun aLockedConsoleNeedsItsCookie() = runBlocking {
        FakeConsole { _, _, headers -> if (headers["cookie"] == "a=b") 200 to "[$install]" else 401 to "" }.use { console ->
            assertEquals(JobsResult.Unauthorized, ConsoleJobs.jobs("127.0.0.1", console.port, 2_000, null))
            val open = ConsoleJobs.jobs("127.0.0.1", console.port, 2_000, "a=b") as JobsResult.Jobs
            assertEquals("Peppa Pig", open.jobs.single().name)
        }
    }

    @Test
    fun summaryCountsWhatRuns() {
        val job = ConsoleJobs.parse("[$install]")!!.single()
        val orbit = OrbitJob(id = "a", status = "downloading", received = 70.0, total = 100.0).live()
        val both = ActiveJobs.of(mapOf("one" to listOf(job, orbit), "two" to emptyList()))
        assertEquals(mapOf(NoticeKind.TRANSFERS to 1, NoticeKind.DOWNLOADS to 1), both.counts)
        assertEquals(70, both.percent)
        assertEquals("one", both.console)
        assertFalse(both.orbit)
        assertTrue(ActiveJobs.of(mapOf("one" to listOf(orbit))).orbit)
        assertNull(ActiveJobs.of(mapOf("one" to listOf(orbit), "two" to listOf(orbit))).console)
        assertEquals(0, ActiveJobs.of(emptyMap()).total)
    }
}
