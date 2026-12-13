package dev.ps5tools.remote.data

import android.os.SystemClock
import java.io.File
import java.io.IOException
import java.security.MessageDigest
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

data class ReadyUpdate(val version: String, val file: File)

class AppUpdater(
    private val dir: File,
    private val installed: String,
    private val store: SettingsStore,
    private val scope: CoroutineScope,
) {
    private val ready = MutableStateFlow<ReadyUpdate?>(null)
    private val later = MutableStateFlow<Set<String>>(emptySet())
    private var lastCheck = 0L

    val enabled: Flow<Boolean> = store.appUpdates

    val prompt: StateFlow<ReadyUpdate?> = combine(ready, later, store.appUpdates) { update, skipped, on ->
        update?.takeIf { on && it.version !in skipped && it.file.isFile }
    }.stateIn(scope, SharingStarted.Eagerly, null)

    fun start() {
        scope.launch { cleanUp() }
        scope.launch {
            store.appUpdates.collectLatest { on ->
                if (!on) return@collectLatest
                if (lastCheck != 0L) {
                    val wait = lastCheck + INTERVAL_MS - SystemClock.elapsedRealtime()
                    if (wait > 0) delay(wait)
                }
                while (true) {
                    lastCheck = SystemClock.elapsedRealtime()
                    check()
                    delay(INTERVAL_MS)
                }
            }
        }
    }

    fun later(version: String) {
        later.update { it + version }
    }

    fun setEnabled(on: Boolean) {
        scope.launch { store.setAppUpdates(on) }
    }

    private suspend fun check() {
        cleanUp()
        val reply = Http.fetch(AppUpdates.LATEST_URL, TIMEOUT_MS, MAX_JSON, AppUpdates.HEADERS)?.takeIf { it.code == 200 } ?: return
        val plan = AppUpdates.parseRelease(reply.body)?.let { AppUpdates.plan(it, installed) } ?: return
        if (ready.value?.let { it.version == plan.version && it.file.isFile } == true) return
        val sums = Http.fetch(plan.sums.url, TIMEOUT_MS, MAX_SUMS, AppUpdates.HEADERS)?.takeIf { it.code == 200 } ?: return
        val expected = AppUpdates.expectedSum(sums.body, plan.apk.name) ?: return
        val file = fetchApk(plan, expected) ?: return
        ready.value = ReadyUpdate(plan.version, file)
    }

    private suspend fun fetchApk(plan: UpdatePlan, expected: String): File? = withContext(Dispatchers.IO) {
        if (!dir.isDirectory && !dir.mkdirs()) return@withContext null
        val target = File(dir, plan.apk.name)
        if (target.isFile && sha256(target) == expected) return@withContext target
        target.delete()
        val part = File(dir, plan.apk.name + AppUpdates.PART_SUFFIX)
        val limit = if (plan.apk.size > 0) plan.apk.size else MAX_APK
        val ok = Http.download(plan.apk.url, part, DOWNLOAD_TIMEOUT_MS, minOf(limit, MAX_APK), AppUpdates.HEADERS)
        if (!ok || sha256(part) != expected || !part.renameTo(target)) {
            part.delete()
            return@withContext null
        }
        target
    }

    private suspend fun cleanUp() = withContext(Dispatchers.IO) {
        dir.listFiles()?.filter { it.isFile && AppUpdates.stale(it.name, installed) }?.forEach { it.delete() }
    }

    private fun sha256(file: File): String? = try {
        val digest = MessageDigest.getInstance("SHA-256")
        file.inputStream().use { input ->
            val buf = ByteArray(64 * 1024)
            while (true) {
                val r = input.read(buf)
                if (r < 0) break
                digest.update(buf, 0, r)
            }
        }
        digest.digest().joinToString("") { "%02x".format(it) }
    } catch (_: IOException) {
        null
    }

    private companion object {
        const val INTERVAL_MS = 12 * 60 * 60 * 1000L
        const val TIMEOUT_MS = 15_000
        const val DOWNLOAD_TIMEOUT_MS = 60_000
        const val MAX_JSON = 1024 * 1024
        const val MAX_SUMS = 64 * 1024
        const val MAX_APK = 512L * 1024 * 1024
    }
}
