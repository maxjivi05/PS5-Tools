package dev.ps5tools.remote.data

import android.content.res.AssetManager
import androidx.annotation.StringRes
import dev.ps5tools.remote.R
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.net.InetSocketAddress
import java.net.Socket
import java.net.SocketTimeoutException
import java.net.URLEncoder
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.intOrNull
import kotlinx.serialization.json.jsonPrimitive

class PayloadBundle(val version: String, val files: List<Pair<String, ByteArray>>) {
    val eboot: ByteArray get() = files.first { it.first == EBOOT }.second
    val icon: ByteArray get() = files.first { it.first == ICON }.second

    companion object {
        const val EBOOT = "eboot.elf"
        private const val ICON = "sce_sys/icon0.png"
        private const val ROOT = "payload"
        private val NAMES = listOf(EBOOT, "homebrew.js", ICON)

        suspend fun load(assets: AssetManager): PayloadBundle? = withContext(Dispatchers.IO) {
            try {
                val version = assets.open("$ROOT/version").use { it.readBytes() }.toString(Charsets.UTF_8).trim()
                PayloadBundle(version, NAMES.map { name -> name to assets.open("$ROOT/$name").use { it.readBytes() } })
            } catch (_: IOException) {
                null
            }
        }
    }
}

enum class InstallStep { SENDING, STARTING, COPYING, AUTOLOAD, TILE }

sealed interface InstallResult {
    data class Done(val info: DiscoverInfo, val autoload: Boolean, val tile: Boolean = true) : InstallResult
    data class Failed(@StringRes val message: Int) : InstallResult
}

object Installer {
    const val HOMEBREW_DIR = "/data/homebrew/PS5-Tools"
    private const val SELF_ELF = "ps5-tools.elf"
    private val HEADERS = mapOf("X-PS5T" to "1")
    private const val API_MS = 8_000
    private const val UPLOAD_MS = 30_000
    const val START_MS = 45_000L
    private const val AUTOLOAD_MS = 20_000L
    private const val TILE_MS = 30_000L
    const val TILE_PATH = "/api/system/tile"
    private const val MAX_BODY = 64 * 1024
    private const val LOADER_REPLY_MS = 2_500
    const val LOADER_QUIET_MS = 60_000L

    private class Abort(@StringRes val reason: Int) : Exception()

    suspend fun install(ip: String, bundle: PayloadBundle, running: DiscoverInfo?, viaPldmgr: Boolean, step: (InstallStep) -> Unit): InstallResult = try {
        val port = running?.port ?: DEFAULT_HTTP_PORT
        val info = if (running == null) {
            step(InstallStep.SENDING)
            val link = if (viaPldmgr) {
                if (!PayloadManager.load(ip, SELF_ELF, bundle.eboot)) throw Abort(R.string.install_error_pldmgr)
                null
            } else {
                sendElf(ip, bundle.eboot)
            }
            try {
                step(InstallStep.STARTING)
                waitUntil(ip, port) { true }
            } finally {
                withContext(Dispatchers.IO) { runCatching { link?.close() } }
            }
        } else {
            running
        }
        step(InstallStep.COPYING)
        copyHomebrew(ip, info.port, bundle)
        val current = if (info.version != bundle.version) {
            step(InstallStep.STARTING)
            restart(ip, info.port)
            waitUntil(ip, info.port) { it.version == bundle.version }
        } else {
            info
        }
        step(InstallStep.AUTOLOAD)
        val autoload = addToAutoload(ip, current.port)
        step(InstallStep.TILE)
        InstallResult.Done(current, autoload, addToHomeScreen(ip, current.port))
    } catch (e: Abort) {
        InstallResult.Failed(e.reason)
    }

    private suspend fun sendElf(ip: String, elf: ByteArray): Socket {
        val socket = Socket()
        val reply = withContext(Dispatchers.IO) {
            try {
                socket.let { s ->
                    s.connect(InetSocketAddress(ip, Loader.PORT), 4_000)
                    s.soTimeout = LOADER_REPLY_MS
                    s.getOutputStream().apply { write(elf); flush() }
                    s.shutdownOutput()
                    val out = ByteArrayOutputStream()
                    val buf = ByteArray(1024)
                    try {
                        while (out.size() < 4096) {
                            val n = s.getInputStream().read(buf)
                            if (n < 0) break
                            out.write(buf, 0, n)
                        }
                    } catch (_: SocketTimeoutException) {
                    }
                    out.toString(Charsets.UTF_8.name())
                }
            } catch (_: IOException) {
                runCatching { socket.close() }
                null
            }
        } ?: throw Abort(R.string.install_error_loader)
        if (Loader.rejected(reply)) {
            withContext(Dispatchers.IO) { runCatching { socket.close() } }
            throw Abort(R.string.install_error_rejected)
        }
        return socket
    }

    private suspend fun waitUntil(ip: String, port: Int, ready: (DiscoverInfo) -> Boolean): DiscoverInfo {
        val end = System.currentTimeMillis() + START_MS
        while (System.currentTimeMillis() < end) {
            ConsoleProbe.discover(ip, port, 2_000)?.let { if (ready(it)) return it }
            delay(1_000)
        }
        throw Abort(R.string.install_error_start)
    }

    private suspend fun call(method: String, ip: String, port: Int, path: String, body: ByteArray?, type: String, timeout: Int): HttpReply {
        val reply = Http.request(method, ip, port, path, timeout, MAX_BODY, HEADERS + ("Content-Type" to type), body)
            ?: throw Abort(R.string.install_error_api)
        if (reply.code == 401) throw Abort(R.string.install_error_auth)
        return reply
    }

    private suspend fun post(ip: String, port: Int, path: String, json: String): HttpReply =
        call("POST", ip, port, path, json.toByteArray(), "application/json", API_MS)

    private fun enc(s: String): String = URLEncoder.encode(s, "UTF-8")

    private suspend fun copyHomebrew(ip: String, port: Int, bundle: PayloadBundle) {
        val dirs = linkedSetOf("/data/homebrew", HOMEBREW_DIR)
        bundle.files.map { it.first.substringBeforeLast('/', "") }.filter { it.isNotEmpty() }.forEach { dirs += "$HOMEBREW_DIR/$it" }
        for (dir in dirs) {
            val r = post(ip, port, "/api/fs/mkdir", """{"path":${JsonPrimitive(dir)}}""")
            if (r.code !in 200..299 && r.code != 409) throw Abort(R.string.install_error_copy)
        }
        for ((name, bytes) in bundle.files) {
            val dir = (HOMEBREW_DIR + "/" + name).substringBeforeLast('/')
            val file = name.substringAfterLast('/')
            val r = call("PUT", ip, port, "/api/fs/upload?dir=${enc(dir)}&name=${enc(file)}&overwrite=1", bytes, "application/octet-stream", UPLOAD_MS)
            if (r.code !in 200..299) throw Abort(if (r.code == 507) R.string.install_error_space else R.string.install_error_copy)
        }
    }

    private suspend fun restart(ip: String, port: Int) {
        val r = post(ip, port, "/api/system/restart", "{}")
        if (r.code == 409) throw Abort(R.string.install_error_busy)
        if (r.code !in 200..299) throw Abort(R.string.install_error_start)
    }

    private suspend fun addToAutoload(ip: String, port: Int): Boolean =
        runJob(ip, port, post(ip, port, "/api/autoload/self", "{}"), "added", AUTOLOAD_MS) { it.booleanOrNull != null }

    private suspend fun addToHomeScreen(ip: String, port: Int): Boolean = try {
        val status = Http.get(ip, port, TILE_PATH, API_MS, MAX_BODY, HEADERS)
        when (tileState(status?.code, status?.body?.let(::parse))) {
            TileState.CURRENT -> true
            TileState.UNSUPPORTED -> false
            TileState.NEEDED -> runJob(ip, port, post(ip, port, TILE_PATH, "{}"), "installed", TILE_MS) { it.booleanOrNull == true }
        }
    } catch (_: Abort) {
        false
    }

    enum class TileState { UNSUPPORTED, CURRENT, NEEDED }

    fun tileState(code: Int?, body: JsonObject?): TileState {
        if (code == null || code !in 200..299 || body == null) return TileState.UNSUPPORTED
        val flag = { key: String -> (body[key] as? JsonPrimitive)?.booleanOrNull }
        if (flag("supported") != true) return TileState.UNSUPPORTED
        return if (flag("installed") == true && flag("current") == true) TileState.CURRENT else TileState.NEEDED
    }

    fun jobOutcome(job: JsonObject?, key: String, accept: (JsonPrimitive) -> Boolean): Boolean? =
        when ((job?.get("state") as? JsonPrimitive)?.content) {
            "done" -> ((job["result"] as? JsonObject)?.get(key) as? JsonPrimitive)?.let(accept) ?: false
            "failed", "cancelled" -> false
            else -> null
        }

    private suspend fun runJob(ip: String, port: Int, start: HttpReply, key: String, limit: Long, accept: (JsonPrimitive) -> Boolean): Boolean {
        if (start.code !in 200..299) return false
        val id = parse(start.body)?.get("job")?.jsonPrimitive?.intOrNull ?: return false
        val end = System.currentTimeMillis() + limit
        while (System.currentTimeMillis() < end) {
            val j = Http.get(ip, port, "/api/jobs?id=$id", API_MS, MAX_BODY, HEADERS)?.let { parse(it.body) }
            jobOutcome(j, key, accept)?.let { return it }
            delay(400)
        }
        return false
    }

    private fun parse(body: String): JsonObject? = try {
        appJson.parseToJsonElement(body) as? JsonObject
    } catch (_: IllegalArgumentException) {
        null
    }
}
