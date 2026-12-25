package dev.ps5tools.remote.data

import java.io.File
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.net.HttpURLConnection
import java.net.URL
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.job
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

data class HttpReply(val code: Int, val body: String)

object Http {
    suspend fun get(
        host: String,
        port: Int,
        path: String,
        timeoutMs: Int,
        maxBody: Int,
        headers: Map<String, String> = emptyMap(),
    ): HttpReply? = request("GET", host, port, path, timeoutMs, maxBody, headers, null, false)

    suspend fun request(
        method: String,
        host: String,
        port: Int,
        path: String,
        timeoutMs: Int,
        maxBody: Int,
        headers: Map<String, String> = emptyMap(),
        body: ByteArray? = null,
        errorBody: Boolean = true,
    ): HttpReply? = exchange(method, host, port, path, timeoutMs, maxBody, headers, errorBody, body?.size?.toLong()) { it.write(body) }

    suspend fun upload(
        method: String,
        host: String,
        port: Int,
        path: String,
        timeoutMs: Int,
        maxBody: Int,
        headers: Map<String, String>,
        size: Long,
        open: () -> InputStream?,
        onProgress: (Long) -> Unit,
    ): HttpReply? {
        val job = currentCoroutineContext().job
        return exchange(method, host, port, path, timeoutMs, maxBody, headers, true, size) { out ->
            val input = open() ?: throw IOException("unreadable")
            input.use {
                val buf = ByteArray(64 * 1024)
                var total = 0L
                while (true) {
                    job.ensureActive()
                    val n = input.read(buf)
                    if (n < 0) break
                    out.write(buf, 0, n)
                    total += n
                    onProgress(total)
                }
            }
        }
    }

    private suspend fun exchange(
        method: String,
        host: String,
        port: Int,
        path: String,
        timeoutMs: Int,
        maxBody: Int,
        headers: Map<String, String>,
        errorBody: Boolean,
        size: Long?,
        write: (OutputStream) -> Unit,
    ): HttpReply? = withContext(Dispatchers.IO) {
        val conn = try {
            URL("http", host, port, path).openConnection() as HttpURLConnection
        } catch (_: IOException) {
            return@withContext null
        }
        val stop = launch(start = CoroutineStart.UNDISPATCHED) {
            try {
                awaitCancellation()
            } finally {
                conn.disconnect()
            }
        }
        try {
            conn.requestMethod = method
            conn.connectTimeout = timeoutMs
            conn.readTimeout = timeoutMs
            conn.instanceFollowRedirects = false
            conn.useCaches = false
            conn.setRequestProperty("Accept", "application/json")
            headers.forEach { (k, v) -> conn.setRequestProperty(k, v) }
            if (size != null) {
                conn.doOutput = true
                conn.setFixedLengthStreamingMode(size)
                conn.outputStream.use(write)
            }
            val code = conn.responseCode
            val stream = if (code in 200..299) conn.inputStream else if (errorBody) conn.errorStream else null
            HttpReply(code, stream?.use { readCapped(it, maxBody) ?: return@withContext null } ?: "")
        } catch (_: IOException) {
            null
        } finally {
            stop.cancel()
        }
    }

    suspend fun fetch(
        url: String,
        timeoutMs: Int,
        maxBody: Int,
        headers: Map<String, String> = emptyMap(),
    ): HttpReply? = withContext(Dispatchers.IO) {
        val conn = openHttps(url, timeoutMs, headers) ?: return@withContext null
        try {
            val code = conn.responseCode
            val stream = if (code in 200..299) conn.inputStream else null
            HttpReply(code, stream?.use { readCapped(it, maxBody) ?: return@withContext null } ?: "")
        } catch (_: IOException) {
            null
        } finally {
            conn.disconnect()
        }
    }

    suspend fun download(
        url: String,
        target: File,
        timeoutMs: Int,
        maxBytes: Long,
        headers: Map<String, String> = emptyMap(),
        onProgress: ((Long) -> Unit)? = null,
    ): Boolean = withContext(Dispatchers.IO) {
        val conn = openHttps(url, timeoutMs, headers) ?: return@withContext false
        pull(conn, maxBytes, onProgress) { target.outputStream() }
    }

    suspend fun save(url: String, timeoutMs: Int, headers: Map<String, String>, open: (String?) -> OutputStream?): Boolean = withContext(Dispatchers.IO) {
        val conn = openUrl(url, timeoutMs, headers, setOf("http", "https"), redirects = false) ?: return@withContext false
        pull(conn, Long.MAX_VALUE, null, open)
    }

    private fun pull(conn: HttpURLConnection, maxBytes: Long, onProgress: ((Long) -> Unit)?, open: (String?) -> OutputStream?): Boolean {
        return try {
            if (conn.responseCode !in 200..299) return false
            var total = 0L
            conn.inputStream.use { input ->
                (open(conn.getHeaderField("Content-Disposition")) ?: return false).use { out ->
                    val buf = ByteArray(64 * 1024)
                    while (true) {
                        val r = input.read(buf)
                        if (r < 0) break
                        total += r
                        if (total > maxBytes) return false
                        out.write(buf, 0, r)
                        onProgress?.invoke(total)
                    }
                }
            }
            true
        } catch (_: IOException) {
            false
        } finally {
            conn.disconnect()
        }
    }

    private fun openHttps(url: String, timeoutMs: Int, headers: Map<String, String>): HttpURLConnection? =
        openUrl(url, timeoutMs, headers, setOf("https"), redirects = true)

    private fun openUrl(url: String, timeoutMs: Int, headers: Map<String, String>, schemes: Set<String>, redirects: Boolean): HttpURLConnection? {
        val conn = try {
            val parsed = URL(url)
            if (parsed.protocol !in schemes) return null
            parsed.openConnection() as HttpURLConnection
        } catch (_: IOException) {
            return null
        }
        conn.connectTimeout = timeoutMs
        conn.readTimeout = timeoutMs
        conn.instanceFollowRedirects = redirects
        conn.useCaches = false
        headers.forEach { (k, v) -> conn.setRequestProperty(k, v) }
        return conn
    }

    private fun readCapped(input: InputStream, max: Int): String? {
        val out = java.io.ByteArrayOutputStream()
        val buf = ByteArray(16 * 1024)
        while (true) {
            val r = input.read(buf)
            if (r < 0) break
            if (out.size() + r > max) return null
            out.write(buf, 0, r)
        }
        return out.toString(Charsets.UTF_8.name())
    }
}
