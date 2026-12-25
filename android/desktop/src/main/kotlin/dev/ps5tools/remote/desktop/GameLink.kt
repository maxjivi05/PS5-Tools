package dev.ps5tools.remote.desktop

import dev.ps5tools.remote.data.appJson
import java.io.IOException
import java.net.HttpURLConnection
import java.net.InetAddress
import java.net.URI
import java.net.URLEncoder
import java.nio.ByteBuffer
import java.nio.channels.FileChannel
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.StandardCopyOption.ATOMIC_MOVE
import java.nio.file.StandardOpenOption.CREATE_NEW
import java.nio.file.StandardOpenOption.WRITE
import java.security.MessageDigest
import java.util.concurrent.atomic.AtomicLong
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.cancel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.supervisorScope
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit
import kotlinx.coroutines.withContext
import kotlinx.serialization.KSerializer
import kotlinx.serialization.Serializable

enum class LinkState { OFFLINE, SIGN_IN, OUTDATED, READY }

data class GameTransfer(val name: String, val toConsole: Boolean, val done: Long, val total: Long, val rate: Long, val checking: Boolean = false)

@Serializable
private data class Hello(val id: String, val name: String, val os: String, val folders: List<ListedFolder>, val games: List<ListedGame>)

@Serializable
private data class LinkTask(
    val task: Int = 0,
    val kind: String = "",
    val session: Int = 0,
    val what: String = "",
    val key: String = "",
    val file: String = "",
    val folder: String = "",
    val title: String = "",
    val name: String = "",
    val version: String = "",
    val source: String = "",
    val type: String = "",
    val ps4: Boolean = false,
    val size: Long = 0,
    val files: List<StoredFile> = emptyList(),
)

@Serializable
private data class Report(val id: String, val task: Int, val state: String = "", val done: Long, val rate: Long = 0, val digest: String = "", val error: String = "")

@Serializable
private data class Next(val next: String = "")

@Serializable
private data class Want(val off: Long = -1, val len: Int = 0, val closed: Boolean = false)

@Serializable
private data class SignIn(val user: String, val password: String)

private class StoreFailure(val reason: String) : IOException(reason)

private class Dropped : CancellationException("dropped")

private class Reply(val code: Int, val body: ByteArray, val cookie: String?)

class GameLink(private val host: String, private val port: Int, private val pcId: String, private val folders: () -> List<Path>) {
    private val current = MutableStateFlow(LinkState.OFFLINE)
    private val moving = MutableStateFlow<GameTransfer?>(null)
    private val ended = MutableStateFlow(0)
    private var cookie: String? = null

    val state: StateFlow<LinkState> = current
    val transfer: StateFlow<GameTransfer?> = moving
    val finished: StateFlow<Int> get() = ended

    suspend fun run(): Unit = supervisorScope {
        var greeted = 0L
        val started = HashSet<Int>()
        while (true) {
            val now = System.nanoTime() / 1_000_000
            if (current.value != LinkState.READY || now - greeted > HELLO_MS) {
                current.value = hello()
                greeted = now
                if (current.value != LinkState.READY) {
                    delay(RETRY_MS)
                    continue
                }
            }
            val reply = call("GET", "/api/pc/poll?id=$pcId")
            if (reply == null || reply.code != 200) {
                current.value = LinkState.OFFLINE
                continue
            }
            val task = decode(LinkTask.serializer(), reply) ?: continue
            if (task.task == 0) continue
            report(Report(pcId, task.task, "working", 0))
            if (started.add(task.task)) launch { perform(task) }
        }
    }

    suspend fun refresh() {
        current.value = hello()
    }

    suspend fun signIn(user: String, password: String): Boolean {
        val body = appJson.encodeToString(SignIn.serializer(), SignIn(user, password)).toByteArray()
        val reply = call("POST", "/api/auth/login", body)
        if (reply?.code != 200) return false
        cookie = reply.cookie?.substringBefore(';')
        refresh()
        return current.value == LinkState.READY
    }

    private suspend fun hello(): LinkState {
        val body = withContext(Dispatchers.IO) {
            val all = GameFolders(folders())
            appJson.encodeToString(Hello.serializer(), Hello(pcId, computerName(), if (Host.windows) "windows" else "linux", all.folders(), all.games())).toByteArray()
        }
        return when (call("POST", "/api/pc/hello", body)?.code) {
            200 -> LinkState.READY
            401 -> LinkState.SIGN_IN
            404 -> LinkState.OUTDATED
            else -> LinkState.OFFLINE
        }
    }

    private suspend fun perform(task: LinkTask) {
        try {
            when (task.kind) {
                "serve" -> serve(task)
                "store" -> store(task)
            }
        } catch (_: Dropped) {
            return
        } catch (_: IOException) {
            return
        } finally {
            moving.value = null
            ended.update { it + 1 }
        }
    }

    private suspend fun serve(task: LinkTask) = coroutineScope {
        val all = GameFolders(folders())
        val source = withContext(Dispatchers.IO) { all.source(task.key, task.what, task.file) } ?: return@coroutineScope
        val name = withContext(Dispatchers.IO) { all.games() }.firstOrNull { it.key == task.key }?.name.orEmpty()
        val meter = Meter()
        repeat(WORKERS) {
            launch(Dispatchers.IO) {
                var failures = 0
                while (failures < RETRIES) {
                    val reply = call("GET", "/api/pkg/want?id=${task.session}")
                    val want = reply?.takeIf { it.code == 200 }?.let { decode(Want.serializer(), it) }
                    if (want?.closed == true || reply?.code == 404) return@launch
                    if (want == null) {
                        failures++
                        delay(RETRY_MS)
                        continue
                    }
                    if (want.off < 0) continue
                    val sent = call("PUT", "/api/pkg/give?id=${task.session}&off=${want.off}", source.read(want.off, want.len))
                    if (sent?.code == 200) failures = 0 else failures++
                    meter.add(want.len.toLong())
                    if (task.what != "manifest") moving.value = GameTransfer(name, true, minOf(meter.done, source.size), source.size, meter.rate())
                }
            }
        }
    }

    private suspend fun store(task: LinkTask) = coroutineScope {
        val scope = this
        val root = GameFolders(folders()).root(task.folder)
        val target = root?.resolve(GameFolders.folderName(task.name, task.title))
        val part = target?.resolveSibling(target.fileName.toString() + GameFolders.PART)
        val meter = Meter()
        var phase = Report(pcId, task.task, "working", 0)
        val watcher = launch {
            while (true) {
                val next = report(phase.copy(done = meter.done, rate = meter.rate()))
                if (next == "drop") scope.cancel(Dropped())
                moving.value = GameTransfer(task.name, false, meter.done, task.size, meter.rate())
                delay(REPORT_MS)
            }
        }
        try {
            if (target == null || part == null) throw StoreFailure("write")
            withContext(Dispatchers.IO) {
                if (Files.exists(target)) throw StoreFailure("exists")
                if (Files.getFileStore(root).usableSpace < task.size + SPARE) throw StoreFailure("space")
                GameFolders.removeTree(part)
                Files.createDirectories(part)
            }
            copyAll(task, part, meter)
            watcher.cancel()
            moving.value = GameTransfer(task.name, false, task.size, task.size, 0, checking = true)
            val files = check(task, part)
            withContext(Dispatchers.IO) {
                val game = StoredGame(task.title, task.name, task.version, task.type, task.ps4, task.source, files)
                Files.writeString(part.resolve(GameFolders.MANIFEST), appJson.encodeToString(StoredGame.serializer(), game))
            }
            val digest = MessageDigest.getInstance("SHA-256").apply { files.forEach { update("${it.sha256}\n".toByteArray()) } }.digest()
            phase = Report(pcId, task.task, "done", task.size, digest = GameFolders.hex(digest))
            while (true) {
                when (report(phase)) {
                    "keep" -> break
                    "drop" -> throw Dropped()
                }
                delay(REPORT_MS)
            }
            withContext(Dispatchers.IO) { Files.move(part, target, ATOMIC_MOVE) }
            repeat(RETRIES) { if (report(Report(pcId, task.task, done = -1)) != null) return@coroutineScope refresh() }
        } catch (failure: IOException) {
            watcher.cancel()
            report(Report(pcId, task.task, "failed", 0, error = (failure as? StoreFailure)?.reason ?: "write"))
            throw failure
        } finally {
            withContext(NonCancellable + Dispatchers.IO) {
                try {
                    part?.let(GameFolders::removeTree)
                } catch (_: IOException) {
                    Unit
                }
            }
        }
    }

    private suspend fun copyAll(task: LinkTask, part: Path, meter: Meter) = coroutineScope {
        val gate = Semaphore(WORKERS)
        withContext(Dispatchers.IO) {
            task.files.forEach { file ->
                val path = GameFolders.inside(part, file.rel) ?: throw StoreFailure("write")
                Files.createDirectories(path.parent)
                FileChannel.open(path, CREATE_NEW, WRITE).close()
            }
        }
        task.files.flatMap { file -> (0 until file.size step PIECE).map { file to it } }.forEach { (file, offset) ->
            gate.acquire()
            launch(Dispatchers.IO) {
                try {
                    piece(file, GameFolders.inside(part, file.rel)!!, offset, minOf(PIECE, file.size - offset), meter)
                } finally {
                    gate.release()
                }
            }
        }
    }

    private suspend fun piece(file: StoredFile, path: Path, offset: Long, length: Long, meter: Meter) {
        var got = 0L
        var failures = 0
        while (got < length) {
            val before = got
            try {
                val from = offset + got
                val conn = open("GET", "/api/fs/download?path=${encode(file.path)}")
                conn.setRequestProperty("Range", "bytes=$from-${offset + length - 1}")
                try {
                    if (conn.responseCode != 206) throw IOException("refused")
                    FileChannel.open(path, WRITE).use { channel ->
                        conn.inputStream.use { input ->
                            val buffer = ByteArray(256 * 1024)
                            while (got < length) {
                                val n = input.read(buffer)
                                if (n < 0) break
                                val data = ByteBuffer.wrap(buffer, 0, n)
                                while (data.hasRemaining()) channel.write(data, offset + got + data.position())
                                got += n
                                meter.add(n.toLong())
                            }
                        }
                    }
                } finally {
                    conn.disconnect()
                }
            } catch (error: IOException) {
                failures = if (got > before) 1 else failures + 1
                if (failures > RETRIES) throw error
                delay(RETRY_MS)
            }
        }
    }

    private suspend fun check(task: LinkTask, part: Path): List<StoredFile> = coroutineScope {
        val scope = this
        val gate = Semaphore(WORKERS)
        val meter = Meter()
        val watcher = launch {
            while (true) {
                if (report(Report(pcId, task.task, "working", task.size)) == "drop") scope.cancel(Dropped())
                moving.value = GameTransfer(task.name, false, meter.done, task.size, meter.rate(), checking = true)
                delay(REPORT_MS)
            }
        }
        val files = task.files.map { file ->
            async(Dispatchers.IO) {
                gate.withPermit { StoredFile(file.rel, file.size, GameFolders.sha256(GameFolders.inside(part, file.rel)!!) { meter.add(it.toLong()) }) }
            }
        }.awaitAll()
        watcher.cancel()
        files
    }

    private suspend fun report(report: Report): String? =
        call("POST", "/api/pc/report", appJson.encodeToString(Report.serializer(), report).toByteArray())?.takeIf { it.code == 200 }?.let { decode(Next.serializer(), it)?.next }

    private fun open(method: String, path: String): HttpURLConnection {
        val conn = URI("http://$host:$port$path").toURL().openConnection() as HttpURLConnection
        conn.requestMethod = method
        conn.connectTimeout = CONNECT_MS
        conn.readTimeout = READ_MS
        conn.instanceFollowRedirects = false
        conn.useCaches = false
        conn.setRequestProperty("X-PS5T", "1")
        cookie?.let { conn.setRequestProperty("Cookie", it) }
        return conn
    }

    private suspend fun call(method: String, path: String, body: ByteArray? = null): Reply? = withContext(Dispatchers.IO) {
        try {
            val conn = open(method, path)
            try {
                if (body != null) {
                    conn.doOutput = true
                    conn.setFixedLengthStreamingMode(body.size)
                    conn.outputStream.use { it.write(body) }
                }
                val code = conn.responseCode
                val stream = if (code in 200..299) conn.inputStream else conn.errorStream
                Reply(code, stream?.use { it.readBytes() } ?: ByteArray(0), conn.getHeaderField("Set-Cookie"))
            } finally {
                conn.disconnect()
            }
        } catch (_: IOException) {
            null
        }
    }

    private fun <T> decode(serializer: KSerializer<T>, reply: Reply): T? = try {
        appJson.decodeFromString(serializer, reply.body.decodeToString())
    } catch (_: IllegalArgumentException) {
        null
    }

    private class Meter {
        private val total = AtomicLong()
        private val marks = ArrayDeque<Pair<Long, Long>>()
        val done: Long get() = total.get()

        fun add(bytes: Long) {
            total.addAndGet(bytes)
        }

        @Synchronized
        fun rate(): Long {
            val now = System.nanoTime() / 1_000_000
            marks.addLast(now to done)
            while (marks.size > 2 && now - marks.first().first > WINDOW_MS) marks.removeFirst()
            val (at, before) = marks.first()
            return if (now - at < 300) 0 else (done - before) * 1000 / (now - at)
        }
    }

    companion object {
        private const val WORKERS = 4
        private const val RETRIES = 5
        private const val PIECE = 8L * 1024 * 1024
        private const val SPARE = 1_000_000_000L
        private const val HELLO_MS = 60_000L
        private const val RETRY_MS = 2_000L
        private const val REPORT_MS = 500L
        private const val WINDOW_MS = 5_000L
        private const val CONNECT_MS = 4_000
        private const val READ_MS = 60_000

        fun encode(text: String): String = URLEncoder.encode(text, "UTF-8").replace("+", "%20")

        fun computerName(): String = System.getenv("COMPUTERNAME")?.takeIf { it.isNotBlank() } ?: nameFile() ?: try {
            InetAddress.getLocalHost().hostName
        } catch (_: IOException) {
            "PC"
        }

        private fun nameFile(): String? = try {
            Files.readString(Path.of("/proc/sys/kernel/hostname")).trim().ifEmpty { null }
        } catch (_: IOException) {
            null
        }
    }
}
