package dev.ps5tools.remote.desktop

import dev.ps5tools.remote.data.appJson
import java.io.IOException
import java.nio.ByteBuffer
import java.nio.channels.FileChannel
import java.nio.file.FileVisitResult
import java.nio.file.Files
import java.nio.file.LinkOption.NOFOLLOW_LINKS
import java.nio.file.Path
import java.nio.file.SimpleFileVisitor
import java.nio.file.StandardOpenOption.READ
import java.nio.file.attribute.BasicFileAttributes
import java.security.MessageDigest
import kotlinx.serialization.Serializable

@Serializable
data class StoredFile(val rel: String, val size: Long, val sha256: String = "", val path: String = "")

@Serializable
data class StoredGame(
    val title: String,
    val name: String,
    val version: String = "",
    val type: String,
    val ps4: Boolean = false,
    val source: String = "",
    val files: List<StoredFile>,
)

@Serializable
data class ListedGame(
    val key: String,
    val folder: String,
    val title: String,
    val name: String,
    val version: String,
    val type: String,
    val ps4: Boolean,
    val size: Long,
    val manifest: Long,
)

@Serializable
data class ListedFolder(val id: String, val name: String, val free: Long, val total: Long)

class GameSource(private val parts: List<Pair<Path, Long>>) {
    val size: Long = parts.sumOf { it.second }

    fun read(offset: Long, length: Int): ByteArray {
        val out = ByteBuffer.allocate(length)
        var start = 0L
        for ((path, size) in parts) {
            val at = offset + out.position()
            if (out.hasRemaining() && at < start + size && size > 0) {
                FileChannel.open(path, READ).use { channel ->
                    channel.position(at - start)
                    val part = out.duplicate().limit(minOf(out.limit().toLong(), out.position() + start + size - at).toInt())
                    while (part.hasRemaining()) if (channel.read(part) < 0) throw IOException("short file")
                    out.position(part.position())
                }
            }
            start += size
        }
        if (out.hasRemaining()) throw IOException("outside the game")
        return out.array()
    }
}

class GameFolders(val roots: List<Path>) {
    fun id(root: Path): String = short(root.toString())

    fun root(id: String): Path? = roots.firstOrNull { id(it) == id }

    fun folders(): List<ListedFolder> = roots.mapNotNull { root ->
        try {
            val store = Files.getFileStore(root)
            ListedFolder(id(root), root.toString().takeLast(NAME_MAX), store.usableSpace / STEP * STEP, store.totalSpace)
        } catch (_: IOException) {
            null
        }
    }

    fun games(): List<ListedGame> = found().map { it.first }

    fun path(key: String): Path? = found().firstOrNull { it.first.key == key }?.second

    fun source(key: String, what: String, file: String): GameSource? {
        val base = path(key) ?: return null
        if (Files.isRegularFile(base, NOFOLLOW_LINKS)) return GameSource(listOf(base to Files.size(base)))
        if (what == "manifest") return base.resolve(MANIFEST).let { GameSource(listOf(it to Files.size(it))) }
        val game = manifest(base) ?: return null
        val files = if (what == "file") game.files.filter { it.rel == file } else game.files
        return GameSource(files.map { (inside(base, it.rel) ?: return null) to it.size })
    }

    private fun found(): List<Pair<ListedGame, Path>> = roots.flatMap { root ->
        children(root).flatMap { path ->
            when {
                path.fileName.toString().endsWith(PART) -> emptyList()
                Files.isRegularFile(path.resolve(MANIFEST), NOFOLLOW_LINKS) -> listOfNotNull(stored(root, path))
                Files.isDirectory(path, NOFOLLOW_LINKS) -> children(path).mapNotNull { loose(root, it) }
                else -> listOfNotNull(loose(root, path))
            }
        }
    }

    private fun stored(root: Path, path: Path): Pair<ListedGame, Path>? {
        val game = manifest(path) ?: return null
        val length = Files.size(path.resolve(MANIFEST))
        return ListedGame(short(path.toString()), id(root), game.title, game.name, game.version, game.type, game.ps4, game.files.sumOf { it.size }, length) to path
    }

    private fun loose(root: Path, path: Path): Pair<ListedGame, Path>? {
        val name = path.fileName.toString()
        if (!name.lowercase().let { it.endsWith(".pkg") || it.endsWith(".fpkg") } || !Files.isRegularFile(path, NOFOLLOW_LINKS)) return null
        return ListedGame(short(path.toString()), id(root), "", name.substringBeforeLast('.').take(NAME_MAX), "", "file", false, Files.size(path), 0) to path
    }

    companion object {
        const val MANIFEST = "ps5-tools-game.json"
        const val PART = ".ps5t-part"
        private const val NAME_MAX = 120
        private const val STEP = 100_000_000L
        private val UNSAFE = Regex("[<>:\"/\\\\|?*\\p{Cntrl}]+")

        fun manifest(folder: Path): StoredGame? = try {
            appJson.decodeFromString(StoredGame.serializer(), Files.readString(folder.resolve(MANIFEST)))
        } catch (_: IOException) {
            null
        } catch (_: IllegalArgumentException) {
            null
        }

        fun inside(base: Path, rel: String): Path? {
            val parts = rel.split('/')
            if (parts.any { it.isBlank() || it == "." || it == ".." || UNSAFE.containsMatchIn(it) }) return null
            val path = parts.fold(base) { at, part -> at.resolve(part) }.normalize()
            return path.takeIf { it.startsWith(base.normalize()) }
        }

        fun folderName(name: String, title: String): String =
            "${name.replace(UNSAFE, " ").trim(' ', '.').take(NAME_MAX).ifEmpty { title }} [${title.filter(Char::isLetterOrDigit)}]"

        fun removeTree(root: Path) {
            if (!Files.exists(root, NOFOLLOW_LINKS)) return
            Files.walkFileTree(root, object : SimpleFileVisitor<Path>() {
                override fun visitFile(file: Path, attrs: BasicFileAttributes): FileVisitResult {
                    Files.delete(file)
                    return FileVisitResult.CONTINUE
                }

                override fun postVisitDirectory(dir: Path, exc: IOException?): FileVisitResult {
                    if (exc != null) throw exc
                    Files.delete(dir)
                    return FileVisitResult.CONTINUE
                }
            })
        }

        fun sha256(path: Path, onRead: (Int) -> Unit = {}): String {
            val digest = MessageDigest.getInstance("SHA-256")
            val buffer = ByteArray(1024 * 1024)
            Files.newInputStream(path).use { input ->
                while (true) {
                    val n = input.read(buffer)
                    if (n < 0) break
                    digest.update(buffer, 0, n)
                    onRead(n)
                }
            }
            return hex(digest.digest())
        }

        fun hex(bytes: ByteArray): String = bytes.joinToString("") { "%02x".format(it) }

        private fun short(text: String): String = hex(MessageDigest.getInstance("SHA-256").digest(text.toByteArray())).take(24)

        private fun children(folder: Path): List<Path> = try {
            Files.list(folder).use { all -> all.sorted().toList() }
        } catch (_: IOException) {
            emptyList()
        }
    }
}
