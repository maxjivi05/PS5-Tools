package dev.ps5tools.remote.data

import android.os.SystemClock
import java.io.File
import java.io.IOException
import java.security.MessageDigest
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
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

sealed interface AppUpdate {
    val version: String

    data class Available(override val version: String) : AppUpdate

    data class Downloading(override val version: String, val progress: Float?) : AppUpdate

    data class Ready(override val version: String, val file: File) : AppUpdate

    data class Failed(override val version: String) : AppUpdate
}

class AppUpdater(
    private val dir: File,
    private val installed: String,
    private val store: SettingsStore,
    private val scope: CoroutineScope,
) {
    private val state = MutableStateFlow<AppUpdate?>(null)
    private val later = MutableStateFlow<Set<String>>(emptySet())
    private var plan: UpdatePlan? = null
    private var download: Job? = null
    private var lastCheck = 0L

    val enabled: Flow<Boolean> = store.appUpdates

    val prompt: StateFlow<AppUpdate?> = combine(state, later, store.appUpdates) { update, skipped, on ->
        update?.takeIf { on && it.version !in skipped }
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
        if (state.value is AppUpdate.Downloading) {
            download?.cancel()
            state.value = AppUpdate.Available(version)
        }
        later.update { it + version }
    }

    fun held(name: String?): File? = AppUpdates.held(dir, name)

    fun download() {
        val p = plan ?: return
        if (download?.isActive == true) return
        state.value = AppUpdate.Downloading(p.version, null)
        download = scope.launch {
            val file = fetch(p)
            state.value = if (file != null) AppUpdate.Ready(p.version, file) else AppUpdate.Failed(p.version)
        }
    }

    fun setEnabled(on: Boolean) {
        scope.launch { store.setAppUpdates(on) }
    }

    private suspend fun check() {
        cleanUp()
        if (download?.isActive == true) return
        val reply = Http.fetch(AppUpdates.LATEST_URL, TIMEOUT_MS, MAX_JSON, AppUpdates.HEADERS)?.takeIf { it.code == 200 } ?: return
        val found = AppUpdates.parseRelease(reply.body)?.let { AppUpdates.plan(it, installed) } ?: return
        val current = state.value
        if (current?.version == found.version && current !is AppUpdate.Failed) return
        plan = found
        state.value = AppUpdate.Available(found.version)
    }

    private suspend fun fetch(plan: UpdatePlan): File? {
        val sums = Http.fetch(plan.sums.url, TIMEOUT_MS, MAX_SUMS, AppUpdates.HEADERS)?.takeIf { it.code == 200 } ?: return null
        val expected = AppUpdates.expectedSum(sums.body, plan.apk.name) ?: return null
        return fetchApk(plan, expected)
    }

    private suspend fun fetchApk(plan: UpdatePlan, expected: String): File? = withContext(Dispatchers.IO) {
        if (!dir.isDirectory && !dir.mkdirs()) return@withContext null
        val target = File(dir, plan.apk.name)
        if (target.isFile && sha256(target) == expected) return@withContext target
        target.delete()
        val part = File(dir, plan.apk.name + AppUpdates.PART_SUFFIX)
        val limit = if (plan.apk.size > 0) plan.apk.size else MAX_APK
        val job = coroutineContext[Job]
        var shown = -1
        val ok = try {
            Http.download(plan.apk.url, part, DOWNLOAD_TIMEOUT_MS, minOf(limit, MAX_APK), AppUpdates.HEADERS) { done ->
                if (job?.isActive == false) throw CancellationException()
                val pct = if (plan.apk.size > 0) (done * 100 / plan.apk.size).toInt().coerceIn(0, 100) else -1
                if (pct >= 0 && pct != shown) {
                    shown = pct
                    state.value = AppUpdate.Downloading(plan.version, pct / 100f)
                }
            }
        } catch (e: CancellationException) {
            part.delete()
            throw e
        }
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
