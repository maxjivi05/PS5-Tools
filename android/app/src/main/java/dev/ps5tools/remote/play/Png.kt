package dev.ps5tools.remote.play

import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.util.zip.InflaterInputStream
import kotlin.math.abs

object Png {
    fun decode(bytes: ByteArray): Picture {
        val data = ByteBuffer.wrap(bytes)
        data.position(8)
        val packed = ByteArrayOutputStream()
        var width = 0
        var height = 0
        var channels = 0
        while (data.remaining() > 8) {
            val size = data.getInt()
            val type = ByteArray(4).also(data::get).toString(Charsets.US_ASCII)
            val body = ByteArray(size).also(data::get)
            data.getInt()
            if (type == "IHDR") {
                val head = ByteBuffer.wrap(body)
                width = head.getInt()
                height = head.getInt()
                channels = when (body[9].toInt()) {
                    2 -> 3
                    6 -> 4
                    else -> 0
                }
                require(body[8].toInt() == 8 && channels != 0 && body[12].toInt() == 0) { "unsupported PNG" }
            } else if (type == "IDAT") {
                packed.write(body)
            }
        }
        val raw = InflaterInputStream(packed.toByteArray().inputStream()).readBytes()
        val stride = width * channels
        var above = IntArray(stride)
        val rgb = IntArray(width * height)
        for (y in 0 until height) {
            val at = y * (stride + 1)
            val line = IntArray(stride)
            for (i in 0 until stride) {
                val a = if (i >= channels) line[i - channels] else 0
                val b = above[i]
                val c = if (i >= channels) above[i - channels] else 0
                val guess = when (raw[at].toInt()) {
                    1 -> a
                    2 -> b
                    3 -> (a + b) / 2
                    4 -> listOf(a, b, c).minByOrNull { abs(a + b - c - it) }!!
                    else -> 0
                }
                line[i] = raw[at + 1 + i].toInt() + guess and 0xff
            }
            for (x in 0 until width) rgb[y * width + x] = line[x * channels] shl 16 or (line[x * channels + 1] shl 8) or line[x * channels + 2]
            above = line
        }
        return Picture(width, height, rgb)
    }
}
