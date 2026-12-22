package dev.ps5tools.remote.play

class YuvPlane(val bytes: ByteArray, val rowStride: Int, val pixelStride: Int) {
    fun at(x: Int, y: Int): Int = bytes[y * rowStride + x * pixelStride].toInt() and 0xff
}

object YuvPicture {
    fun of(left: Int, top: Int, width: Int, height: Int, y: YuvPlane, u: YuvPlane, v: YuvPlane): Picture {
        val rgb = IntArray(width * height)
        for (row in 0 until height) for (column in 0 until width) {
            val px = left + column
            val py = top + row
            val l = 298 * (y.at(px, py) - 16)
            val cb = u.at(px / 2, py / 2) - 128
            val cr = v.at(px / 2, py / 2) - 128
            val r = (l + 459 * cr + 128 shr 8).coerceIn(0, 255)
            val g = (l - 55 * cb - 136 * cr + 128 shr 8).coerceIn(0, 255)
            val b = (l + 541 * cb + 128 shr 8).coerceIn(0, 255)
            rgb[row * width + column] = r shl 16 or (g shl 8) or b
        }
        return Picture(width, height, rgb)
    }
}
