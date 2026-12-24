package dev.ps5tools.remote.desktop

import dev.ps5tools.remote.data.DiscoverInfo
import dev.ps5tools.remote.data.RpKeys
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.attribute.PosixFilePermissions
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class SettingsFileTest {
    @get:Rule
    val folder = TemporaryFolder()

    private val file: Path get() = folder.root.toPath().resolve("config/ps5-tools-remote/settings.json")
    private val keys = RpKeys("0".repeat(32), "1".repeat(32), "aa")

    private fun mode(path: Path) = PosixFilePermissions.toString(Files.getPosixFilePermissions(path))

    @Test
    fun keysSurviveARestartInAPrivateFile() = runBlocking {
        val store = SettingsFile(file)
        val id = store.saveLan("192.0.2.10", DiscoverInfo(app = "ps5-tools", name = "PS5"))
        store.savePairing(id, keys, "192.0.2.10")
        assertEquals("rw-------", mode(file))
        assertEquals("rwx------", mode(file.parent))
        assertEquals(listOf(file.fileName.toString()), Files.list(file.parent).use { all -> all.map { it.fileName.toString() }.toList() })
        val console = SettingsFile(file).consoles.first().single()
        assertEquals(keys, console.rp)
        assertEquals("192.0.2.10", console.lanIp)
    }

    @Test
    fun aSecondWindowKeepsWhatTheFirstOneSaved() = runBlocking {
        val first = SettingsFile(file)
        val second = SettingsFile(file)
        first.saveLan("192.0.2.10", DiscoverInfo(app = "ps5-tools", name = "One"))
        second.saveLan("192.0.2.11", DiscoverInfo(app = "ps5-tools", name = "Two"))
        assertEquals(setOf("One", "Two"), SettingsFile(file).consoles.first().map { it.name }.toSet())
    }

    @Test
    fun aBrokenFileStartsEmpty() = runBlocking {
        Files.createDirectories(file.parent)
        Files.writeString(file, "{broken")
        assertTrue(SettingsFile(file).consoles.first().isEmpty())
    }

    @Test
    fun aFolderThatCannotBeWrittenKeepsChangesInMemory() = runBlocking {
        val blocked = folder.newFile("blocked").toPath()
        val store = SettingsFile(blocked.resolve("settings.json"))
        store.saveLan("192.0.2.10", DiscoverInfo(app = "ps5-tools", name = "One"))
        store.saveLan("192.0.2.11", DiscoverInfo(app = "ps5-tools", name = "Two"))
        store.setOnboarded()
        assertEquals(setOf("One", "Two"), store.consoles.first().map { it.name }.toSet())
        assertTrue(store.onboarded.first())
        Files.delete(blocked)
        store.saveLan("192.0.2.12", DiscoverInfo(app = "ps5-tools", name = "Three"))
        assertEquals(setOf("One", "Two", "Three"), SettingsFile(blocked.resolve("settings.json")).consoles.first().map { it.name }.toSet())
    }

    @Test
    fun followsTheXdgFolder() {
        assertEquals(Path.of("/x/ps5-tools-remote/settings.json"), SettingsFile.path(mapOf("XDG_CONFIG_HOME" to "/x", "HOME" to "/h")::get))
        assertEquals(Path.of("/h/.config/ps5-tools-remote/settings.json"), SettingsFile.path(mapOf("XDG_CONFIG_HOME" to "x", "HOME" to "/h")::get))
    }
}
