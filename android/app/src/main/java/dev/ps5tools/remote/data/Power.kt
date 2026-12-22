package dev.ps5tools.remote.data

enum class Power { AWAKE, REST, UNREACHABLE }

object StreamReason {
    fun inUse(reason: String): Boolean = reason.endsWith("8b10", ignoreCase = true)
}
