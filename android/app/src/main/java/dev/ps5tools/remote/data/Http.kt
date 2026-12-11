package dev.ps5tools.remote.data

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
