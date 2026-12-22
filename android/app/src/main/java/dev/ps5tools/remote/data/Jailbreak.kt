package dev.ps5tools.remote.data

import dev.ps5tools.remote.BuildConfig

enum class Jailbreak { NONE, READY, FIRST_TIME, MANUAL }

object Firmware {
    fun parse(systemVersion: String?): Int? = systemVersion?.takeIf { v -> v.length == 8 && v.all { it.isDigit() } }?.take(4)?.toInt()?.takeIf { it > 0 }

    fun jailbreak(firmware: Int?, paired: Boolean): Jailbreak = when {
        firmware == null || firmware !in BuildConfig.JAILBREAK_MIN..BuildConfig.JAILBREAK_KNOWN_MAX -> Jailbreak.NONE
        !paired -> Jailbreak.FIRST_TIME
        firmware > BuildConfig.JAILBREAK_MAX -> Jailbreak.MANUAL
        else -> Jailbreak.READY
    }
}
