package dev.ps5tools.remote.data

import java.io.File
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.longOrNull

data class ReleaseAsset(val name: String, val url: String, val size: Long)

data class Release(val version: String, val assets: List<ReleaseAsset>)

data class UpdatePlan(val version: String, val apk: ReleaseAsset, val sums: ReleaseAsset)

object AppUpdates {
    const val LATEST_URL = "https://api.github.com/repos/maxjivi05/PS5-Tools/releases/latest"
    const val SUMS_NAME = "SHA256SUMS"
    val HEADERS = mapOf("Accept" to "application/vnd.github+json", "User-Agent" to "PS5-Tools-Remote")

    private val SUM_LINE = Regex("""^([0-9a-fA-F]{64})\s+\*?(\S.*)$""")
    private val APK_NAME = Regex("""^PS5-Tools-Remote-(.+)\.apk$""")

    fun apkName(version: String): String = "PS5-Tools-Remote-$version.apk"

    fun versionOfApk(name: String): String? = APK_NAME.find(name)?.groupValues?.get(1)

    fun versionOfTag(tag: String?): String? = tag?.trim()?.removePrefix("v")?.removePrefix("V")?.takeIf { it.isNotEmpty() }

    fun parseRelease(body: String): Release? {
        val o = try {
            appJson.parseToJsonElement(body) as? JsonObject
        } catch (_: IllegalArgumentException) {
            null
        } ?: return null
        if (o.flag("draft") || o.flag("prerelease")) return null
        val version = versionOfTag(o.text("tag_name")) ?: return null
        val assets = (o["assets"] as? JsonArray).orEmpty().mapNotNull { it as? JsonObject }.mapNotNull { a ->
            val name = a.text("name") ?: return@mapNotNull null
            val url = a.text("browser_download_url") ?: return@mapNotNull null
            ReleaseAsset(name, url, (a["size"] as? JsonPrimitive)?.longOrNull ?: 0L)
        }
        return Release(version, assets)
    }

    fun plan(release: Release, installed: String): UpdatePlan? {
        if (!Versions.newer(release.version, installed)) return null
        val apk = release.assets.firstOrNull { it.name == apkName(release.version) } ?: return null
        val sums = release.assets.firstOrNull { it.name == SUMS_NAME } ?: return null
        return UpdatePlan(release.version, apk, sums)
    }

    fun expectedSum(sums: String, filename: String): String? = sums.lineSequence()
        .mapNotNull { SUM_LINE.find(it.trim())?.groupValues }
        .firstOrNull { it[2].trim() == filename }
        ?.get(1)?.lowercase()

    fun stale(name: String, installed: String): Boolean {
        val version = versionOfApk(name.removeSuffix(PART_SUFFIX)) ?: return true
        return name.endsWith(PART_SUFFIX) || !Versions.newer(version, installed)
    }

    fun held(dir: File, name: String?): File? =
        name?.takeIf { versionOfApk(it) != null && File(it).name == it }?.let { File(dir, it) }?.takeIf { it.isFile }

    const val PART_SUFFIX = ".part"

    private fun JsonObject.text(key: String): String? = (this[key] as? JsonPrimitive)?.takeIf { it.isString }?.contentOrNull

    private fun JsonObject.flag(key: String): Boolean = (this[key] as? JsonPrimitive)?.booleanOrNull == true
}
