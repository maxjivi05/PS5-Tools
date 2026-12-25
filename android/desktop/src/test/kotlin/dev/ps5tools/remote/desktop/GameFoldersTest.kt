package dev.ps5tools.remote.desktop

import dev.ps5tools.remote.data.appJson
import java.nio.file.Files
import java.nio.file.Path
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeFalse
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class GameFoldersTest {
    @get:Rule
    val folder = TemporaryFolder()

    private val root: Path get() = folder.root.toPath()

    private fun game(name: String, vararg files: Pair<String, ByteArray>): Path {
        val base = Files.createDirectories(root.resolve(name))
        files.forEach { (rel, data) -> base.resolve(rel).let { Files.createDirectories(it.parent).run { Files.write(it, data) } } }
        val game = StoredGame("PPSA11111", "A Game", "01.00", "folder", false, "A Game", files.map { StoredFile(it.first, it.second.size.toLong(), "x") })
        Files.writeString(base.resolve(GameFolders.MANIFEST), appJson.encodeToString(StoredGame.serializer(), game))
        return base
    }

    @Test
    fun aStoredGameIsServedAsOneStream() {
        game("A Game [PPSA11111]", "one.bin" to ByteArray(10) { it.toByte() }, "empty" to ByteArray(0), "sub/two.bin" to ByteArray(5) { (100 + it).toByte() })
        val all = GameFolders(listOf(root))
        val listed = all.games().single()
        assertEquals(15L, listed.size)
        assertEquals("A Game", listed.name)
        val source = all.source(listed.key, "all", "")!!
        assertEquals(15L, source.size)
        assertArrayEquals(byteArrayOf(8, 9, 100, 101), source.read(8, 4))
        assertArrayEquals(byteArrayOf(104), source.read(14, 1))
        assertEquals(5L, all.source(listed.key, "file", "sub/two.bin")!!.size)
        assertEquals(listed.manifest, all.source(listed.key, "manifest", "")!!.size)
    }

    @Test
    fun packagesAreFoundAndUnfinishedCopiesAreNot() {
        Files.write(root.resolve("Loose Game.PKG"), ByteArray(7))
        Files.write(Files.createDirectories(root.resolve("More")).resolve("inside.fpkg"), ByteArray(3))
        Files.write(root.resolve("notes.txt"), ByteArray(3))
        game("Half [PPSA11111]" + GameFolders.PART, "a" to ByteArray(1))
        val all = GameFolders(listOf(root))
        assertEquals(setOf("Loose Game", "inside"), all.games().map { it.name }.toSet())
        assertArrayEquals(ByteArray(7), all.source(all.games().first { it.name == "Loose Game" }.key, "file", "")!!.read(0, 7))
    }

    @Test
    fun pathsStayInsideTheGame() {
        for (bad in listOf("../x", "a/../../x", "/etc/x", "", "a//b", "a\\b", "C:/x", "a/./b")) assertNull(bad, GameFolders.inside(root, bad))
        assertEquals(root.resolve("a").resolve("größe.txt"), GameFolders.inside(root, "a/größe.txt"))
        assertEquals("Peppa Pig World [PPSA09806]", GameFolders.folderName("Peppa Pig: World", "PPSA09806").replace("  ", " "))
        assertEquals("PPSA1 [PPSA1]", GameFolders.folderName("../", "PPSA1"))
    }

    @Test
    fun cleaningUpDoesNotFollowLinks() {
        assumeFalse(Host.windows)
        val kept = Files.write(Files.createDirectories(root.resolve("kept")).resolve("file"), ByteArray(1))
        val part = Files.createDirectories(root.resolve("part"))
        Files.createSymbolicLink(part.resolve("link"), kept.parent)
        GameFolders.removeTree(part)
        assertTrue(Files.exists(kept))
        assertFalse(Files.exists(part))
    }

    @Test
    fun foldersAndIdentitySurviveARestart() = runBlocking {
        val file = root.resolve("settings.json")
        val store = SettingsFile(file)
        val id = store.computerId()
        store.updateGameFolders { it + "/games" + "/games" }
        assertEquals(listOf("/games"), SettingsFile(file).gameFolders.first())
        assertEquals(id, SettingsFile(file).computerId())
        assertTrue(Regex("[a-z0-9-]{16,39}").matches(id))
    }
}
