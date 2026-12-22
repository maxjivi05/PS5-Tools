package dev.ps5tools.remote.data

import java.io.ByteArrayInputStream
import java.io.File
import java.io.InputStream
import java.net.InetAddress
import java.net.ServerSocket
import java.nio.file.Files
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.cancelChildren
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.job
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class LosslessTest {
    private class Request(val line: String, val headers: Map<String, String>, val body: Int)

    private class FakeConsole(private val answer: (Request) -> Pair<Int, String>) : AutoCloseable {
        private val server = ServerSocket(0, 8, InetAddress.getByName("127.0.0.1"))
        val requests = mutableListOf<Request>()
        val started = CountDownLatch(1)
        val gone = CountDownLatch(1)
        var stall = false
        var cut = false
        val port get() = server.localPort

        init {
            thread(isDaemon = true) {
                while (!server.isClosed) {
                    val client = runCatching { server.accept() }.getOrNull() ?: break
                    client.use { runCatching { serve(it.getInputStream(), it.getOutputStream()) } }
                }
            }
        }

        private fun serve(input: InputStream, output: java.io.OutputStream) {
            val head = StringBuilder()
            while (!head.endsWith("\r\n\r\n")) head.append(input.read().also { if (it < 0) return }.toChar())
            val lines = head.trim().split("\r\n")
            val headers = lines.drop(1).associate { it.substringBefore(':').lowercase() to it.substringAfter(':').trim() }
            val length = headers["content-length"]?.toInt() ?: 0
            var got = 0
            val buf = ByteArray(8192)
            while (got < length) {
                if (got > 0 && cut) return
                if (got > 0) started.countDown()
                if (got > 0 && stall) {
                    try {
                        while (input.read(buf) >= 0) Unit
                    } finally {
                        gone.countDown()
                    }
                    return
                }
                val n = input.read(buf)
                if (n < 0) return
                got += n
            }
            val request = Request(lines[0].substringBeforeLast(' '), headers, got)
            synchronized(requests) { requests += request }
            val (code, body) = answer(request)
            output.write("HTTP/1.1 $code X\r\nContent-Length: ${body.toByteArray().size}\r\nConnection: close\r\n\r\n$body".toByteArray())
            output.flush()
        }

        override fun close() = server.close()
    }

    private val empty = """{"imported":false,"size":0,"version":"","sha256":"","lsfg3":false,"lsfg4":false,"console_ready":false,"reason":"lossless.reason_missing","files":[]}"""
    private val imported = """{"imported":true,"size":9,"version":"3.2.2.0","sha256":"ab","lsfg3":true,"lsfg4":false,"console_ready":false,"reason":"lossless.reason_convert","files":[{"name":"Lossless.dll","size":9,"version":"3.2.2.0","sha256":"ab"}]}"""

    private fun client(console: FakeConsole, cookie: String? = "ps5t=abc") = ConsoleLossless("127.0.0.1", console.port) { cookie }

    private fun refusal(reply: ConsoleLosslessReply) = (reply as ConsoleLosslessReply.Refused).error

    private fun data(size: Int): () -> InputStream = { ByteArrayInputStream(ByteArray(size)) }

    @Test
    fun sendsTheFileWithLoginAndHeader() = runBlocking {
        FakeConsole { if (it.line.startsWith("PUT")) 200 to imported else 200 to empty }.use { console ->
            val progress = mutableListOf<Float>()
            val reply = client(console).send(300_000, data(300_000)) { progress += it }
            val state = (reply as ConsoleLosslessReply.Known).state
            assertTrue(state.imported && state.lsfg3 && !state.ready)
            assertEquals(listOf("GET /api/lossless", "PUT /api/lossless"), console.requests.map { it.line })
            val put = console.requests.last()
            assertEquals(300_000, put.body)
            assertEquals("1", put.headers["x-ps5t"])
            assertEquals("ps5t=abc", put.headers["cookie"])
            assertEquals(1f, progress.last())
        }
    }

    @Test
    fun removesFromTheConsole() = runBlocking {
        FakeConsole { 200 to empty }.use { console ->
            val reply = client(console, "bad\r\nHost: x").remove()
            assertFalse((reply as ConsoleLosslessReply.Known).state.imported)
            assertEquals("DELETE /api/lossless", console.requests.single().line)
            assertEquals("1", console.requests.single().headers["x-ps5t"])
            assertNull(console.requests.single().headers["cookie"])
        }
    }

    @Test
    fun namesEveryRefusal() = runBlocking {
        val cases = listOf(
            Triple(413, "lossless.too_large", ConsoleLosslessError.NOT_LOSSLESS),
            Triple(400, "lossless.not_dll", ConsoleLosslessError.NOT_LOSSLESS),
            Triple(400, "lossless.not_lossless", ConsoleLosslessError.NOT_LOSSLESS),
            Triple(400, "lossless.bad_pack", ConsoleLosslessError.NOT_LOSSLESS),
            Triple(507, "lossless.no_space", ConsoleLosslessError.NO_SPACE),
            Triple(500, "lossless.write_failed", ConsoleLosslessError.FAILED),
            Triple(500, "something.else", ConsoleLosslessError.FAILED),
        )
        for ((code, key, error) in cases) {
            FakeConsole { if (it.line.startsWith("PUT")) code to """{"ok":false,"error":"$key"}""" else 200 to empty }.use { console ->
                assertEquals(key, error, refusal(client(console).send(1000, data(1000)) {}))
            }
        }
    }

    @Test
    fun aFileOverTheLimitIsNeverSent() = runBlocking {
        FakeConsole { 200 to empty }.use { console ->
            assertEquals(ConsoleLosslessError.NOT_LOSSLESS, refusal(client(console).send(LOSSLESS_MAX_BYTES + 1, data(1)) {}))
            assertEquals(ConsoleLosslessError.NOT_LOSSLESS, refusal(client(console).send(0, data(0)) {}))
            assertTrue(console.requests.isEmpty())
        }
    }

    @Test
    fun olderVersionsAndExpiredLoginsStopBeforeTheUpload() = runBlocking {
        FakeConsole { 404 to """{"ok":false,"error":"error.not_found"}""" }.use { console ->
            assertEquals(ConsoleLosslessReply.Unsupported, client(console).send(1000, data(1000)) {})
            assertEquals(1, console.requests.size)
        }
        FakeConsole { 401 to """{"ok":false,"error":"error.login_required"}""" }.use { console ->
            assertEquals(ConsoleLosslessError.SIGN_IN, refusal(client(console).send(1000, data(1000)) {}))
            assertEquals(1, console.requests.size)
        }
        FakeConsole { if (it.line.startsWith("PUT")) 401 to "{}" else 200 to empty }.use { console ->
            assertEquals(ConsoleLosslessError.SIGN_IN, refusal(client(console).send(1000, data(1000)) {}))
        }
    }

    @Test
    fun aCutUploadOrNoConsoleIsAFailure() = runBlocking {
        FakeConsole { 200 to empty }.use { console ->
            console.cut = true
            assertEquals(ConsoleLosslessError.FAILED, refusal(client(console).send(4_000_000, data(4_000_000)) {}))
        }
        val closed = FakeConsole { 200 to empty }.also { it.close() }
        assertEquals(ConsoleLosslessError.OFFLINE, refusal(client(closed).state()))
        FakeConsole { 200 to "<html>" }.use { assertEquals(ConsoleLosslessError.FAILED, refusal(client(it).state())) }
    }

    @Test
    fun cancelEndsAStalledUpload() = runBlocking {
        FakeConsole { 200 to empty }.use { console ->
            console.stall = true
            val job = launch(Dispatchers.IO) { client(console).send(LOSSLESS_MAX_BYTES, { Endless() }) {} }
            assertTrue(console.started.await(5, TimeUnit.SECONDS))
            withTimeout(5_000) { job.cancelAndJoin() }
            assertTrue(console.gone.await(5, TimeUnit.SECONDS))
        }
    }

    private class Endless : InputStream() {
        override fun read() = 0

        override fun read(b: ByteArray, off: Int, len: Int) = len
    }

    private class Tools(var status: Int = LosslessFile.OK, private val bits: Int = 1) : LosslessTools {
        var size = 0L

        override fun build(file: String, shaders: String, progress: (Int, Int) -> Boolean): Int {
            size = File(file).length()
            for (i in 0..4) if (!progress(i, 4)) return LosslessFile.CANCELLED
            if (status == LosslessFile.OK) File(shaders).writeText("cache")
            return status
        }

        override fun models(shaders: String) = bits
    }

    private val dir = Files.createTempDirectory("lossless").toFile()
    private val scope = CoroutineScope(Dispatchers.Default)

    @After
    fun clean() {
        scope.coroutineContext.job.cancelChildren()
        dir.listFiles()?.forEach { it.delete() }
        dir.delete()
    }

    @Test
    fun importKeepsOnlyTheCache() = runBlocking {
        val tools = Tools(bits = 3)
        val file = LosslessFile(dir, scope, tools)
        assertEquals(LosslessModels(), file.state.first { it.models != null }.models)
        file.import { ByteArrayInputStream(ByteArray(1234)) }.join()
        assertEquals(LosslessState(LosslessModels(lsfg3 = true, lsfg4 = true)), file.state.value)
        assertEquals(1234, tools.size)
        assertEquals(listOf("shaders.cache"), dir.list()?.toList())
        file.remove().join()
        assertFalse(file.state.value.ready)
        assertEquals(0, dir.list()?.size)
    }

    @Test
    fun aBadFileKeepsTheOldImport() = runBlocking {
        val tools = Tools()
        val file = LosslessFile(dir, scope, tools)
        file.import { ByteArrayInputStream(ByteArray(10)) }.join()
        for ((status, problem) in listOf(1 to LosslessProblem.FAILED, 2 to LosslessProblem.NOT_LOSSLESS, 3 to LosslessProblem.NOT_LOSSLESS,
            4 to LosslessProblem.NOT_LOSSLESS, 5 to LosslessProblem.FAILED, 6 to LosslessProblem.FAILED, -1 to LosslessProblem.FAILED)) {
            tools.status = status
            file.import { ByteArrayInputStream(ByteArray(10)) }.join()
            assertEquals("$status", problem, file.state.value.problem)
            assertTrue(file.state.value.ready)
        }
        file.import { null }.join()
        assertEquals(LosslessProblem.FAILED, file.state.value.problem)
        file.import { throw SecurityException() }.join()
        assertEquals(LosslessProblem.FAILED, file.state.value.problem)
        assertEquals(listOf("shaders.cache"), dir.list()?.toList())
    }

    @Test
    fun anEndlessFileStopsAtTheLimit() = runBlocking {
        val tools = Tools()
        val file = LosslessFile(dir, scope, tools)
        file.import { Endless() }.join()
        assertEquals(LosslessProblem.NOT_LOSSLESS, file.state.value.problem)
        assertEquals(0, tools.size)
        assertEquals(0, dir.list()?.size)
    }

    @Test
    fun cancelLeavesNothingBehind() = runBlocking {
        val file = LosslessFile(dir, scope, Tools())
        file.import {
            file.cancel()
            ByteArrayInputStream(ByteArray(10))
        }.join()
        assertEquals(LosslessState(LosslessModels()), file.state.value)
        assertEquals(0, dir.list()?.size)
    }
}
