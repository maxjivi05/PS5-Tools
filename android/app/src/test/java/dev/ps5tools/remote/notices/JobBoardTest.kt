package dev.ps5tools.remote.notices

import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.ConsoleJob
import dev.ps5tools.remote.data.ConsoleJobs
import dev.ps5tools.remote.data.LiveJob
import dev.ps5tools.remote.data.NoticeKind
import dev.ps5tools.remote.data.OrbitJob
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class JobBoardTest {
    private val texts = mapOf(
        R.string.notices_percent to "%d%%",
        R.string.orbit_progress to "%s of %s",
        R.string.notices_speed to "%s/s",
        R.string.notices_left_minutes to "%d min left",
        R.string.notices_left_hours to "%d h left",
        R.string.notices_left_both to "%d h %d min left",
        R.string.notices_pair to "%s: %s",
        R.string.notices_saves to "Save backups",
        R.string.job_installing to "Installing",
        R.string.job_installed to "Installed",
        R.string.job_install_failed to "Installation failed",
        R.string.job_copying to "Copying",
        R.string.job_backing_up to "Backing up",
        R.string.job_backed_up to "Backed up",
        R.string.reason_no_space to "Not enough free space",
        R.string.orbit_status_downloading to "Downloading",
        R.string.orbit_status_queued to "Queued",
        R.string.orbit_failed to "Download failed",
    )
    private val board = JobBoard(object : NoticeWords {
        override fun size(bytes: Long) = "$bytes B"
        override fun text(id: Int, vararg args: Any) = texts.getValue(id).format(*args)
    })
    private val install = ConsoleJob(id = 1, type = "games.install", state = "running", detail = "Game", created = 100, done = 450, total = 1000, rate = 10)

    private fun update(vararg jobs: ConsoleJob, off: Set<NoticeKind> = emptySet(), now: Long = 0): BoardUpdate = show(jobs.map { ConsoleJobs.live(it)!! }, off, now)

    private fun show(jobs: List<LiveJob>, off: Set<NoticeKind> = emptySet(), now: Long = 0) = board.update("c", "PS5", jobs, off, now)

    private fun progress(job: ConsoleJob): JobChange.Progress = update(job).changes.filterIsInstance<JobChange.Progress>().single()

    @Test
    fun progressNamesEverythingKnown() {
        val change = progress(install)
        assertEquals("Installing: Game", change.title)
        assertEquals("45% · 450 B of 1000 B · 10 B/s · 1 min left", change.text)
    }

    @Test
    fun unknownPartsAreLeftOut() {
        assertEquals("45% · 450 B of 1000 B", progress(install.copy(id = 2, rate = 0)).text)
        assertEquals("30%", update(install, install.copy(id = 3, done = 0, total = 0, rate = 0, pct = 30)).changes.filterIsInstance<JobChange.Progress>().last().text)
        assertEquals("", progress(install.copy(id = 4, detail = "", done = 0, total = 0, rate = 0)).text)
    }

    @Test
    fun percentStopsBeforeTheEnd() {
        assertEquals("99% · 1000 B of 1000 B", progress(install.copy(done = 1000, rate = 0)).text)
        assertEquals("99%", progress(install.copy(id = 2, total = 0, done = 0, rate = 0, pct = 100)).text)
    }

    @Test
    fun timeLeftRoundsUp() {
        val expected = mapOf(1L to "1 min left", 60L to "1 min left", 61L to "2 min left", 3_540L to "59 min left", 3_541L to "1 h left", 5_400L to "1 h 30 min left", 7_200L to "2 h left")
        expected.entries.forEachIndexed { index, (seconds, text) ->
            assertTrue(text, progress(install.copy(id = 10 + index, done = 0, total = seconds, rate = 1)).text.endsWith(" · $text"))
        }
        assertTrue(progress(install.copy(id = 90, done = 0, total = 1_000_000_000, rate = 1)).text.endsWith("1 B/s"))
    }

    @Test
    fun finishedJobsOnlyShowAfterTheyRan() {
        assertTrue(update(install.copy(state = "done")).changes.isEmpty())
        update(install.copy(id = 2))
        val done = update(install.copy(id = 2, state = "done", done = 1000)).changes.single() as JobChange.Finished
        assertEquals("Game", done.title)
        assertEquals("Installed · 1000 B", done.text)
        assertTrue(update(install.copy(id = 2, state = "done", done = 1000)).changes.isEmpty())
    }

    @Test
    fun failuresNameAKnownReason() {
        update(install, install.copy(id = 2))
        val texts = update(install.copy(state = "failed", error = "error.no_space"), install.copy(id = 2, state = "failed", error = "error.odd")).changes.map { (it as JobChange.Finished).text }
        assertEquals(listOf("Installation failed: Not enough free space", "Installation failed"), texts)
        val orbit = OrbitJob(id = "a", title = "Store", status = "downloading")
        assertEquals("Downloading: Store", (show(listOf(orbit.live())).changes.filterIsInstance<JobChange.Progress>().single()).title)
        val failed = show(listOf(orbit.copy(status = "error", error = "Link expired").live())).changes.single() as JobChange.Finished
        assertEquals("Download failed: Link expired", failed.text)
    }

    @Test
    fun cancelledAndMissingJobsDisappear() {
        update(install)
        assertEquals(listOf(JobChange.Remove("c/ps5tools-100-1")), update(install.copy(state = "cancelled")).changes)
        update(install)
        assertEquals(listOf(JobChange.Remove("c/ps5tools-100-1")), update().changes)
        update(install)
        assertEquals(listOf(JobChange.Remove("c/ps5tools-100-1")), board.clear("c"))
    }

    @Test
    fun switchedOffTypesHideAndDoNotCount() {
        assertEquals(1, update(install).active.size)
        val hidden = update(install, off = setOf(NoticeKind.TRANSFERS))
        assertTrue(hidden.changes.single() is JobChange.Remove)
        assertTrue(hidden.active.isEmpty())
        assertTrue(update(install.copy(state = "done")).changes.isEmpty())
        assertEquals(1, update(install.copy(id = 2), off = setOf(NoticeKind.DOWNLOADS)).active.size)
    }

    @Test
    fun aRestartedConsoleReusesIdsSafely() {
        update(install)
        val changes = update(install.copy(created = 900, detail = "Other", state = "done")).changes
        assertEquals(listOf(JobChange.Remove("c/ps5tools-100-1")), changes)
        assertEquals("Installing: Other", (update(install.copy(created = 901, detail = "Other")).changes.single() as JobChange.Progress).title)
    }

    @Test
    fun quickFileJobsWaitFiveSeconds() {
        val copy = ConsoleJob(id = 1, type = "fs.copy", state = "running", detail = "file", created = 5)
        val first = update(copy, now = 1_000)
        assertTrue(first.changes.isEmpty() && first.active.isEmpty() && first.settling)
        assertTrue(update(copy, now = 5_999).changes.isEmpty())
        val shown = update(copy, now = 6_000)
        assertEquals("Copying: file", (shown.changes.single() as JobChange.Progress).title)
        assertFalse(shown.settling)
        assertTrue(update(copy.copy(id = 2, state = "queued"), now = 60_000).active.isEmpty())
        update(copy.copy(id = 3), now = 60_000)
        assertTrue(update(copy.copy(id = 3, state = "done"), now = 62_000).changes.isEmpty())
    }

    @Test
    fun aBackupWithNothingToSendStaysQuiet() {
        val scan = ConsoleJob(id = 1, type = "backup", state = "running", msg = "job.scanning", detail = "Player", created = 5)
        assertTrue(update(scan).active.isEmpty())
        assertTrue(update(scan.copy(state = "done")).changes.isEmpty())
        val send = scan.copy(id = 2, msg = "job.uploading", detail = "Game")
        assertEquals("Backing up: Game", progress(send).title)
        assertEquals(1, update(send.copy(msg = "job.scanning")).active.size)
        val done = update(send.copy(state = "done")).changes.single() as JobChange.Finished
        assertEquals("Save backups" to "Backed up", done.title to done.text)
    }

    @Test
    fun sameTextIsNotPostedAgain() {
        update(install)
        assertTrue(update(install).changes.isEmpty())
        assertTrue(update(install.copy(rate = 0)).changes.single() is JobChange.Progress)
    }
}
