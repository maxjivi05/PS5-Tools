package dev.ps5tools.remote.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class AppUpdatesTest {
    @get:Rule
    val folder = TemporaryFolder()

    private val sha = "a".repeat(64)
    private val other = "B".repeat(64)

    private fun release(tag: String, draft: Boolean = false, prerelease: Boolean = false, assets: List<String>) = """
        {"tag_name":"$tag","draft":$draft,"prerelease":$prerelease,"assets":[
        ${assets.joinToString(",") { """{"name":"$it","size":1234,"browser_download_url":"https://github.com/maxjivi05/PS5-Tools/releases/download/$tag/$it"}""" }}
        ]}
    """.trimIndent()

    @Test
    fun tagLosesItsLeadingV() {
        assertEquals("1.0.53", AppUpdates.versionOfTag("v1.0.53"))
        assertEquals("1.0.53", AppUpdates.versionOfTag("1.0.53"))
        assertNull(AppUpdates.versionOfTag(""))
        assertNull(AppUpdates.versionOfTag(null))
    }

    @Test
    fun releaseJsonIsParsed() {
        val r = AppUpdates.parseRelease(release("v1.0.53", assets = listOf("PS5-Tools-Remote-1.0.53.apk", "SHA256SUMS")))
        assertNotNull(r)
        assertEquals("1.0.53", r!!.version)
        assertEquals(2, r.assets.size)
        assertEquals(1234L, r.assets[0].size)
        assertTrue(r.assets[0].url.startsWith("https://"))
    }

    @Test
    fun draftsPrereleasesAndJunkAreIgnored() {
        assertNull(AppUpdates.parseRelease(release("v1.0.53", draft = true, assets = emptyList())))
        assertNull(AppUpdates.parseRelease(release("v1.0.53", prerelease = true, assets = emptyList())))
        assertNull(AppUpdates.parseRelease("not json"))
        assertNull(AppUpdates.parseRelease("[]"))
        assertNull(AppUpdates.parseRelease("""{"assets":[]}"""))
    }

    @Test
    fun onlyNewerReleasesWithBothAssetsArePlanned() {
        val full = AppUpdates.parseRelease(release("v1.0.53", assets = listOf("PS5-Tools-1.0.53.zip", "PS5-Tools-Remote-1.0.53.apk", "SHA256SUMS")))!!
        val plan = AppUpdates.plan(full, "1.0.52")
        assertNotNull(plan)
        assertEquals("1.0.53", plan!!.version)
        assertEquals("PS5-Tools-Remote-1.0.53.apk", plan.apk.name)
        assertEquals("SHA256SUMS", plan.sums.name)
        assertNull(AppUpdates.plan(full, "1.0.53"))
        assertNull(AppUpdates.plan(full, "1.1.0"))
        assertNull(AppUpdates.plan(AppUpdates.parseRelease(release("v1.0.53", assets = listOf("SHA256SUMS")))!!, "1.0.52"))
        assertNull(AppUpdates.plan(AppUpdates.parseRelease(release("v1.0.53", assets = listOf("PS5-Tools-Remote-1.0.53.apk")))!!, "1.0.52"))
        assertNull(AppUpdates.plan(AppUpdates.parseRelease(release("v1.0.53", assets = listOf("PS5-Tools-Remote-1.0.52.apk", "SHA256SUMS")))!!, "1.0.52"))
    }

    @Test
    fun versionsCompareNumerically() {
        val r = AppUpdates.parseRelease(release("v1.0.100", assets = listOf("PS5-Tools-Remote-1.0.100.apk", "SHA256SUMS")))!!
        assertNotNull(AppUpdates.plan(r, "1.0.99"))
        assertNull(AppUpdates.plan(r, "1.1.0"))
    }

    @Test
    fun checksumLineIsFoundForTheApk() {
        val sums = """
            $other  PS5-Tools-1.0.53.zip
            $sha  PS5-Tools-Remote-1.0.53.apk
        """.trimIndent()
        assertEquals(sha, AppUpdates.expectedSum(sums, "PS5-Tools-Remote-1.0.53.apk"))
        assertEquals(other.lowercase(), AppUpdates.expectedSum(sums, "PS5-Tools-1.0.53.zip"))
        assertEquals(sha, AppUpdates.expectedSum("$sha *PS5-Tools-Remote-1.0.53.apk\r\n", "PS5-Tools-Remote-1.0.53.apk"))
    }

    @Test
    fun missingOrMalformedChecksumLinesAreRejected() {
        assertNull(AppUpdates.expectedSum("$sha  PS5-Tools-1.0.53.zip", "PS5-Tools-Remote-1.0.53.apk"))
        assertNull(AppUpdates.expectedSum("abc  PS5-Tools-Remote-1.0.53.apk", "PS5-Tools-Remote-1.0.53.apk"))
        assertNull(AppUpdates.expectedSum("$sha  PS5-Tools-Remote-1.0.53.apk.old", "PS5-Tools-Remote-1.0.53.apk"))
        assertNull(AppUpdates.expectedSum("", "PS5-Tools-Remote-1.0.53.apk"))
    }

    @Test
    fun downloadsAtOrBelowTheInstalledVersionAreStale() {
        assertTrue(AppUpdates.stale("PS5-Tools-Remote-1.0.51.apk", "1.0.52"))
        assertTrue(AppUpdates.stale("PS5-Tools-Remote-1.0.52.apk", "1.0.52"))
        assertFalse(AppUpdates.stale("PS5-Tools-Remote-1.0.53.apk", "1.0.52"))
        assertTrue(AppUpdates.stale("PS5-Tools-Remote-1.0.53.apk.part", "1.0.52"))
        assertTrue(AppUpdates.stale("other.bin", "1.0.52"))
    }

    @Test
    fun onlyAnApkInTheUpdateFolderIsRestored() {
        val name = AppUpdates.apkName("1.2.3")
        val apk = folder.newFile(name)
        folder.newFile("other.txt")
        val inner = folder.newFolder("inner")
        assertEquals(apk, AppUpdates.held(folder.root, name))
        assertNull(AppUpdates.held(folder.root, null))
        assertNull(AppUpdates.held(folder.root, "other.txt"))
        assertNull(AppUpdates.held(inner, name))
        assertNull(AppUpdates.held(inner, "../$name"))
        assertNull(AppUpdates.held(inner, apk.absolutePath))
    }
}
