package dev.ps5tools.remote.play

import java.io.File

object Frames {
    val icon: Picture by lazy { Png.decode(generateSequence(File("").absoluteFile) { it.parentFile }.map { File(it, "art/icon0.png") }.first { it.isFile }.readBytes()) }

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
