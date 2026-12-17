package dev.ps5tools.remote.data

import java.io.File
import java.io.IOException
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.URL
import kotlinx.coroutines.Dispatchers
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
    ): HttpReply? = withContext(Dispatchers.IO) {
        val conn = try {
            URL("http", host, port, path).openConnection() as HttpURLConnection
        } catch (_: IOException) {
            return@withContext null
        }
        try {
            conn.requestMethod = method
            conn.connectTimeout = timeoutMs
            conn.readTimeout = timeoutMs
            conn.instanceFollowRedirects = false
            conn.useCaches = false
            conn.setRequestProperty("Accept", "application/json")
            headers.forEach { (k, v) -> conn.setRequestProperty(k, v) }
            if (body != null) {
                conn.doOutput = true
                conn.setFixedLengthStreamingMode(body.size)
                conn.outputStream.use { it.write(body) }
            }
            val code = conn.responseCode
            val stream = if (code in 200..299) conn.inputStream else if (errorBody) conn.errorStream else null
            HttpReply(code, stream?.use { readCapped(it, maxBody) ?: return@withContext null } ?: "")
        } catch (_: IOException) {
            null
        } finally {
            conn.disconnect()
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
        try {
            if (conn.responseCode !in 200..299) return@withContext false
            var total = 0L
            conn.inputStream.use { input ->
                target.outputStream().use { out ->
                    val buf = ByteArray(64 * 1024)
                    while (true) {
                        val r = input.read(buf)
                        if (r < 0) break
                        total += r
                        if (total > maxBytes) return@withContext false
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

    private fun openHttps(url: String, timeoutMs: Int, headers: Map<String, String>): HttpURLConnection? {
        val conn = try {
            val parsed = URL(url)
            if (parsed.protocol != "https") return null
            parsed.openConnection() as HttpURLConnection
        } catch (_: IOException) {
            return null
        }
        conn.connectTimeout = timeoutMs
        conn.readTimeout = timeoutMs
        conn.instanceFollowRedirects = true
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
