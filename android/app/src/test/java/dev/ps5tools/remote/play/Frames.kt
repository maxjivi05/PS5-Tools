package dev.ps5tools.remote.play

import java.io.ByteArrayOutputStream
import java.io.File
import java.nio.ByteBuffer
import java.util.zip.InflaterInputStream
import kotlin.math.abs

object Frames {
    val icon: Picture by lazy { png(generateSequence(File("").absoluteFile) { it.parentFile }.map { File(it, "art/icon0.png") }.first { it.isFile }) }

    fun png(file: File): Picture {
        val data = ByteBuffer.wrap(file.readBytes())
        data.position(8)
        val packed = ByteArrayOutputStream()
        var width = 0
        var height = 0
        var channels = 3
        while (data.remaining() > 8) {
            val size = data.getInt()
            val type = ByteArray(4).also(data::get).toString(Charsets.US_ASCII)
            val body = ByteArray(size).also(data::get)
            data.getInt()
            if (type == "IHDR") {
                val head = ByteBuffer.wrap(body)
                width = head.getInt()
                height = head.getInt()
                channels = if (body[9].toInt() == 6) 4 else 3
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

    fun blank(width: Int = 1280, height: Int = 720, color: Int = 0x101216) = Picture(width, height, IntArray(width * height) { color })

    fun Picture.fill(left: Int, top: Int, right: Int, bottom: Int, color: (Int, Int) -> Int): Picture {
        for (y in top until bottom) for (x in left until right) rgb[y * width + x] = color(x - left, y - top)
        return this
    }

    fun Picture.icon(left: Int, top: Int, size: Int): Picture = fill(left, top, left + size, top + size) { x, y ->
        icon.rgb[y * icon.height / size * icon.width + x * icon.width / size]
    }

    fun Picture.button(left: Int = 487, color: Int = 0x1a9fff): Picture = fill(left, 481, left + 150, 530) { _, _ -> color }

    fun Picture.noise(amount: Int): Picture {
        val random = java.util.Random(7)
        for (i in rgb.indices) {
            val c = rgb[i]
            val n = random.nextInt(amount * 2 + 1) - amount
            fun channel(shift: Int) = ((c shr shift and 0xff) + n).coerceIn(0, 255) shl shift
            rgb[i] = channel(16) or channel(8) or channel(0)
        }
        return this
    }
}
