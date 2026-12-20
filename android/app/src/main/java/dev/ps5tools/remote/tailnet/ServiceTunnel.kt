package dev.ps5tools.remote.tailnet

import android.webkit.CookieManager
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket

class ServiceTunnel private constructor(
    private val server: ServerSocket,
    private val consolePort: Int,
    private val servicePort: Int,
    private val cookieUrl: String,
) {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val accept: Job
    val localPort: Int get() = server.localPort

    init {
        accept = scope.launch {
            while (isActive) {
                val client = try {
                    server.accept()
                } catch (_: IOException) {
                    break
                }
                scope.launch { serve(client) }
            }
        }
    }

    private suspend fun serve(client: Socket) {
        val upstream = Socket()
        try {
            upstream.connect(InetSocketAddress(LOOPBACK, consolePort), CONNECT_MS)
            upstream.soTimeout = HANDSHAKE_MS
            upstream.getOutputStream().apply {
                write(request(consolePort, servicePort, cookie()).toByteArray(Charsets.ISO_8859_1))
                flush()
            }
            if (!switched(readHead(upstream.getInputStream()))) throw IOException("refused")
            upstream.soTimeout = 0
            val up = scope.launch { pipe(client.getInputStream(), upstream.getOutputStream()) { upstream.shutdownOutputQuietly() } }
            pipe(upstream.getInputStream(), client.getOutputStream()) { client.shutdownOutputQuietly() }
            up.join()
        } catch (_: Exception) {
        } finally {
            runCatching { upstream.close() }
            runCatching { client.close() }
        }
    }

    private fun cookie(): String? = runCatching { CookieManager.getInstance().getCookie(cookieUrl) }.getOrNull()

    fun close() {
        runCatching { server.close() }
        accept.cancel()
        scope.cancel()
    }

    companion object {
        const val LOOPBACK = "127.0.0.1"
        private const val CONNECT_MS = 5_000
        private const val HANDSHAKE_MS = 10_000
        private const val HEAD_MAX = 8_192
        private const val BUF = 16 * 1024

        fun open(consolePort: Int, servicePort: Int, cookieUrl: String): ServiceTunnel? {
            val server = bind(servicePort) ?: bind(0) ?: return null
            return ServiceTunnel(server, consolePort, servicePort, cookieUrl)
        }

        private fun bind(port: Int): ServerSocket? = try {
            ServerSocket().apply {
                reuseAddress = true
                bind(InetSocketAddress(InetAddress.getByName(LOOPBACK), port), 32)
            }
        } catch (_: IOException) {
            null
        }

        fun request(consolePort: Int, servicePort: Int, cookie: String?): String = buildString {
            append("GET /api/tunnel?port=").append(servicePort).append(" HTTP/1.1\r\n")
            append("Host: ").append(LOOPBACK).append(':').append(consolePort).append("\r\n")
            append("X-PS5T: 1\r\n")
            if (!cookie.isNullOrBlank() && cookie.none { it == '\r' || it == '\n' }) append("Cookie: ").append(cookie).append("\r\n")
            append("\r\n")
        }

        fun switched(head: String?): Boolean {
            val status = head?.substringBefore("\r\n")?.split(' ') ?: return false
            return status.size >= 2 && status[0].startsWith("HTTP/1.") && status[1] == "101"
        }

        private fun readHead(input: InputStream): String? {
            val out = ByteArrayOutputStream()
            var match = 0
            while (out.size() < HEAD_MAX) {
                val b = input.read()
                if (b < 0) return null
                out.write(b)
                match = when {
                    (match == 0 || match == 2) && b == '\r'.code -> match + 1
                    (match == 1 || match == 3) && b == '\n'.code -> match + 1
                    b == '\r'.code -> 1
                    else -> 0
                }
                if (match == 4) return out.toString(Charsets.ISO_8859_1.name())
            }
            return null
        }

        private fun pipe(from: InputStream, to: OutputStream, done: () -> Unit) {
            val buf = ByteArray(BUF)
            try {
                while (true) {
                    val n = from.read(buf)
                    if (n < 0) break
                    to.write(buf, 0, n)
                    to.flush()
                }
            } catch (_: IOException) {
            } finally {
                done()
            }
        }

        private fun Socket.shutdownOutputQuietly() {
            runCatching { if (!isClosed && !isOutputShutdown) shutdownOutput() }
        }
    }
}
