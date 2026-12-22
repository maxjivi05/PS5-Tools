package dev.ps5tools.remote.data

import java.io.InputStream
import java.net.InetAddress
import java.net.ServerSocket
import java.net.SocketException
import kotlin.concurrent.thread

class FakeConsole(private val reply: (method: String, path: String, headers: Map<String, String>) -> Pair<Int, String>) : AutoCloseable {
    private val server = ServerSocket(0, 50, InetAddress.getByName("127.0.0.1"))
    val port: Int get() = server.localPort

    init {
        thread(isDaemon = true) {
            try {
                while (true) server.accept().use { socket ->
                    val input = socket.getInputStream().buffered()
                    val (method, path) = line(input).split(' ')
                    val headers = generateSequence { line(input).takeIf { it.isNotEmpty() } }
                        .associate { it.substringBefore(':').lowercase() to it.substringAfter(':').trim() }
                    repeat(headers["content-length"]?.toInt() ?: 0) { input.read() }
                    val (code, body) = reply(method, path, headers)
                    socket.getOutputStream().write("HTTP/1.1 $code X\r\nContent-Length: ${body.length}\r\nConnection: close\r\n\r\n$body".toByteArray())
                }
            } catch (_: SocketException) {
            }
        }
    }

    private fun line(input: InputStream): String = generateSequence { input.read().takeIf { it >= 0 && it != 10 } }
        .map { it.toChar() }.joinToString("").trimEnd()

    override fun close() = server.close()
}
