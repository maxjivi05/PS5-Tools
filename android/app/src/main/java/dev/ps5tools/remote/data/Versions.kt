package dev.ps5tools.remote.data

object Versions {
    fun newer(candidate: String?, installed: String?): Boolean {
        val a = parts(candidate) ?: return false
        val b = parts(installed) ?: return true
        for (i in 0 until maxOf(a.size, b.size)) {
            val x = a.getOrElse(i) { 0 }
            val y = b.getOrElse(i) { 0 }
            if (x != y) return x > y
        }
        return false
    }

    private fun parts(v: String?): List<Int>? {
        val core = v?.trim()?.removePrefix("v")?.substringBefore('-')?.takeIf { it.isNotEmpty() } ?: return null
        return core.split('.').map { it.toIntOrNull() ?: return null }
    }
}
