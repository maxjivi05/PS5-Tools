package dev.ps5tools.remote.play

import kotlin.math.abs
import kotlin.math.roundToInt
import kotlin.math.sqrt

class Picture(val width: Int, val height: Int, val rgb: IntArray)

class Screen(val tile: Boolean, val ready: Boolean, private val row: FloatArray) {
    fun sameRow(other: Screen): Boolean = row.size == other.row.size && ScreenMatch.distance(row, other.row) < ROW_CHANGE

    private companion object {
        const val ROW_CHANGE = 4f
    }
}

class ScreenMatch(icon: Picture) {
    private val icon = cells(icon, Area(0f, 0f, icon.width.toFloat(), icon.height.toFloat()).inset(), SIDE, SIDE)

    fun read(p: Picture): Screen = Screen(
        tile = score(p, TILE) >= MATCH,
        ready = score(p, LAUNCHER_ICON) >= MATCH && BUTTON.all { blue(p, it) },
        row = cells(p, ROW.scaled(p), ROW_CELLS, 4),
    )

    fun score(p: Picture, area: Area): Float = SHIFTS.maxOf { dx ->
        SHIFTS.maxOf { dy -> similarity(icon, cells(p, area.moved(dx, dy).inset().scaled(p), SIDE, SIDE)) }
    }

    private fun blue(p: Picture, area: Area): Boolean {
        val (r, g, b) = cells(p, area.scaled(p), 1, 1)
        return b > 190f && g in 110f..200f && r < 100f
    }

    data class Area(val left: Float, val top: Float, val right: Float, val bottom: Float) {
        fun moved(dx: Float, dy: Float) = Area(left + dx, top + dy, right + dx, bottom + dy)

        fun inset(): Area {
            val x = (right - left) * INSET
            val y = (bottom - top) * INSET
            return Area(left + x, top + y, right - x, bottom - y)
        }

        fun scaled(p: Picture): Area {
            val x = p.width / WIDTH
            val y = p.height / HEIGHT
            return Area(left * x, top * y, right * x, bottom * y)
        }
    }

    companion object {
        const val MATCH = 0.8f
        private const val WIDTH = 1280f
        private const val HEIGHT = 720f
        private const val INSET = 0.08f
        private const val SIDE = 16
        private const val ROW_CELLS = 64
        private const val FLAT = 4f
        private val SHIFTS = floatArrayOf(-3f, 0f, 3f).toList()
        val TILE = Area(115f, 84f, 227f, 196f)
        val LAUNCHER_ICON = Area(597f, 264f, 683f, 350f)
        private val ROW = Area(33f, 84f, 1240f, 154f)
        private val BUTTON = listOf(Area(494f, 490f, 520f, 522f), Area(602f, 490f, 628f, 522f))

        fun distance(a: FloatArray, b: FloatArray): Float {
            var sum = 0f
            for (i in a.indices) sum += abs(a[i] - b[i])
            return sum / a.size
        }

        private fun similarity(a: FloatArray, b: FloatArray): Float {
            val ma = a.average().toFloat()
            val mb = b.average().toFloat()
            var aa = 0f
            var bb = 0f
            var ab = 0f
            for (i in a.indices) {
                val x = a[i] - ma
                val y = b[i] - mb
                aa += x * x
                bb += y * y
                ab += x * y
            }
            return if (minOf(aa, bb) < a.size * FLAT) 0f else ab / sqrt(aa * bb)
        }

        private fun cells(p: Picture, area: Area, columns: Int, rows: Int): FloatArray {
            val out = FloatArray(columns * rows * 3)
            fun edge(from: Float, to: Float, i: Int, n: Int, limit: Int) = (from + (to - from) * i / n).roundToInt().coerceIn(0, limit)
            for (row in 0 until rows) {
                val y0 = edge(area.top, area.bottom, row, rows, p.height - 1)
                val y1 = edge(area.top, area.bottom, row + 1, rows, p.height).coerceAtLeast(y0 + 1)
                for (column in 0 until columns) {
                    val x0 = edge(area.left, area.right, column, columns, p.width - 1)
                    val x1 = edge(area.left, area.right, column + 1, columns, p.width).coerceAtLeast(x0 + 1)
                    var r = 0
                    var g = 0
                    var b = 0
                    for (y in y0 until y1) for (x in x0 until x1) {
                        val c = p.rgb[y * p.width + x]
                        r += c shr 16 and 0xff
                        g += c shr 8 and 0xff
                        b += c and 0xff
                    }
                    val n = ((y1 - y0) * (x1 - x0)).toFloat()
                    val at = (row * columns + column) * 3
                    out[at] = r / n
                    out[at + 1] = g / n
                    out[at + 2] = b / n
                }
            }
            return out
        }
    }
}
