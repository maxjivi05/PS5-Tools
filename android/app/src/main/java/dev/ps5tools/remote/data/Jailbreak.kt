package dev.ps5tools.remote.data

enum class Jailbreak { NONE, READY, FIRST_TIME, MANUAL }

data class JailbreakRange(val min: Int, val max: Int, val knownMax: Int) {
    fun offer(firmware: Int?, paired: Boolean): Jailbreak = when {
        firmware == null || firmware !in min..knownMax -> Jailbreak.NONE
        !paired -> Jailbreak.FIRST_TIME
        firmware > max -> Jailbreak.MANUAL
        else -> Jailbreak.READY
    }
}

object Firmware {
    fun parse(systemVersion: String?): Int? = systemVersion?.takeIf { v -> v.length == 8 && v.all { it.isDigit() } }?.take(4)?.toInt()?.takeIf { it > 0 }
}
