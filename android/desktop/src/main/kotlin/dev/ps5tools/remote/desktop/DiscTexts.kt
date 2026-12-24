package dev.ps5tools.remote.desktop

import java.util.Locale
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive

class DiscTexts(language: String) {
    private val values: Map<String, String> = read("en") + read(language)

    fun has(key: String): Boolean = key in values

    fun text(key: String, vararg args: Pair<String, String>): String =
        args.fold(values.getValue(key)) { text, (name, value) -> text.replace("{$name}", value) }

    private fun read(language: String): Map<String, String> = Resources.find("web/$language.json")?.use { input ->
        Json.parseToJsonElement(input.readBytes().decodeToString()).jsonObject
            .filterKeys { it.startsWith("discfix.") }.mapValues { it.value.jsonPrimitive.content }
    }.orEmpty()

    companion object {
        val current by lazy { DiscTexts(Locale.getDefault().language) }
    }
}
