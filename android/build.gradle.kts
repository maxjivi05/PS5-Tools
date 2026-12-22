plugins {
    alias(libs.plugins.android.application) apply false
    alias(libs.plugins.compose.multiplatform) apply false
    alias(libs.plugins.kotlin.android) apply false
    alias(libs.plugins.kotlin.compose) apply false
    alias(libs.plugins.kotlin.jvm) apply false
    alias(libs.plugins.kotlin.serialization) apply false
}

val ps5tVersion by extra(file("../VERSION").readText().trim())

val jailbreakLimits by extra(
    Regex("""\{"id": "\w+".*"min": ([\d.]+), "max": ([\d.]+)(.*)""").findAll(file("../tools/gen_launcher.py").readText())
        .map { Triple(it.groupValues[1].toBigDecimal().movePointRight(2).toInt(), it.groupValues[2].toBigDecimal().movePointRight(2).toInt(), "experimental" in it.groupValues[3]) }
        .toList().let { ranges ->
            val stable = ranges.filterNot { it.third }
            mapOf("JAILBREAK_MIN" to stable.minOf { it.first }, "JAILBREAK_MAX" to stable.maxOf { it.second }, "JAILBREAK_KNOWN_MAX" to ranges.maxOf { it.second })
        },
)
