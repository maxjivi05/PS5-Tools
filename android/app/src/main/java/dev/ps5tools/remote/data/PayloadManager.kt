package dev.ps5tools.remote.data

import java.net.URLEncoder
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.contentOrNull

object PayloadManager {
    const val PORT = 8084
    private val HEADERS = mapOf("X-PLDMGR-Request" to "1")
    private const val PROBE_MS = 2_000
    private const val UPLOAD_MS = 60_000
    private const val MAX_BODY = 512 * 1024

    fun url(ip: String): String = "http://$ip:$PORT/"

    fun parseInfo(body: String): String? {
        val o = parse(body) ?: return null
        if ((o["ok"] as? JsonPrimitive)?.booleanOrNull != true) return null
        return (o["version"] as? JsonPrimitive)?.contentOrNull?.let(::parseVersionText)
    }

    private val VERSION = Regex("""\d+(\.\d+)+[0-9a-z.-]*""")

    fun parseVersionText(body: String): String? = body.trim().takeIf { it.length < 32 && VERSION.matches(it) }

    fun findSlot(body: String, filename: String): String? {
        val items = parse(body)?.get("items") as? JsonArray ?: return null
        return items.asSequence().mapNotNull { it as? JsonObject }.firstOrNull {
            (it["kind"] as? JsonPrimitive)?.contentOrNull == "local" && (it["filename"] as? JsonPrimitive)?.contentOrNull == filename
        }?.let { (it["slot"] as? JsonPrimitive)?.contentOrNull?.takeIf(String::isNotEmpty) }
    }

    suspend fun probe(ip: String): String? {
        Http.get(ip, PORT, "/api/v1/info", PROBE_MS, MAX_BODY)?.takeIf { it.code == 200 }?.let { parseInfo(it.body) }?.let { return it }
        return Http.get(ip, PORT, "/version", PROBE_MS, MAX_BODY)?.takeIf { it.code == 200 }?.let { parseVersionText(it.body) }
    }

    suspend fun load(ip: String, filename: String, elf: ByteArray): Boolean {
        val name = URLEncoder.encode(filename, "UTF-8")
        val up = Http.request("POST", ip, PORT, "/manage:upload?filename=$name&mode=replace", UPLOAD_MS, MAX_BODY,
            HEADERS + ("Content-Type" to "application/octet-stream"), elf)
        if (up?.code != 200) return false
        val list = Http.get(ip, PORT, "/list_payloads", PROBE_MS * 5, MAX_BODY) ?: return false
        val slot = findSlot(list.body, filename) ?: return false
        val path = "/loadpayload:" + slot.split('/').joinToString("/") { URLEncoder.encode(it, "UTF-8").replace("+", "%20") }
        return Http.request("POST", ip, PORT, path, UPLOAD_MS, MAX_BODY, HEADERS, ByteArray(0))?.code == 200
    }

    private fun parse(body: String): JsonObject? = try {
        appJson.parseToJsonElement(body) as? JsonObject
    } catch (_: IllegalArgumentException) {
        null
    }
}
