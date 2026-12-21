package dev.ps5tools.remote.data

import android.content.ContentResolver
import android.net.Uri
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.util.concurrent.atomic.AtomicBoolean
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock

const val LOSSLESS_MAX_BYTES = 64L * 1024 * 1024

enum class LosslessProblem { NOT_LOSSLESS, FAILED }

data class LosslessModels(val lsfg3: Boolean = false, val lsfg4: Boolean = false) {
    val any get() = lsfg3 || lsfg4
}

data class LosslessState(
    val models: LosslessModels? = null,
    val progress: Float? = null,
    val problem: LosslessProblem? = null,
) {
    val ready get() = models?.any == true
}

interface LosslessTools {
    fun build(file: String, shaders: String, progress: (Int, Int) -> Boolean): Int

    fun models(shaders: String): Int
}

class LosslessFile(private val dir: File, private val scope: CoroutineScope, private val tools: LosslessTools) {
    private val cache = File(dir, CACHE)
    private val lock = Mutex()
    private val cancelled = AtomicBoolean()
    private val _state = MutableStateFlow(LosslessState())
    val state: StateFlow<LosslessState> = _state.asStateFlow()
    val shaders: String get() = cache.path

    init {
        scope.launch(Dispatchers.IO) {
            lock.withLock {
                File(dir, STAGED).delete()
                val found = models()
                _state.update { it.copy(models = found) }
            }
        }
    }

    fun import(open: () -> InputStream?) = scope.launch(Dispatchers.IO) {
        lock.withLock {
            cancelled.set(false)
            _state.update { it.copy(progress = 0f, problem = null) }
            val problem = build(open)
            val found = models()
            _state.value = LosslessState(found, problem = problem)
        }
    }

    fun import(resolver: ContentResolver, file: Uri) = import { resolver.openInputStream(file) }

    fun cancel() = cancelled.set(true)

    fun remove() = scope.launch(Dispatchers.IO) {
        lock.withLock {
            cache.delete()
            _state.value = LosslessState(models())
        }
    }

    private fun build(open: () -> InputStream?): LosslessProblem? {
        val staged = File(dir, STAGED)
        return try {
            dir.mkdirs()
            val fits = open()?.use { copy(it, staged) } ?: return LosslessProblem.FAILED
            if (!fits) return LosslessProblem.NOT_LOSSLESS
            val status = tools.build(staged.path, cache.path) { done, total ->
                _state.update { it.copy(progress = if (total > 0) done.toFloat() / total else 0f) }
                !cancelled.get()
            }
            problemOf(status)
        } catch (_: IOException) {
            LosslessProblem.FAILED
        } catch (_: SecurityException) {
            LosslessProblem.FAILED
        } finally {
            staged.delete()
        }
    }

    private fun copy(input: InputStream, target: File): Boolean = target.outputStream().use { out ->
        val buf = ByteArray(64 * 1024)
        var total = 0L
        while (!cancelled.get()) {
            val n = input.read(buf)
            if (n < 0) break
            total += n
            if (total > LOSSLESS_MAX_BYTES) return false
            out.write(buf, 0, n)
        }
        true
    }

    private fun models(): LosslessModels {
        val bits = if (cache.isFile) tools.models(cache.path) else 0
        return LosslessModels(lsfg3 = bits and 1 != 0, lsfg4 = bits and 2 != 0)
    }

    companion object {
        private const val CACHE = "shaders.cache"
        private const val STAGED = "import.tmp"
        const val OK = 0
        const val TOO_LARGE = 2
        const val NOT_PE = 3
        const val NO_SHADERS = 4
        const val CANCELLED = 7

        fun problemOf(status: Int): LosslessProblem? = when (status) {
            OK, CANCELLED -> null
            TOO_LARGE, NOT_PE, NO_SHADERS -> LosslessProblem.NOT_LOSSLESS
            else -> LosslessProblem.FAILED
        }
    }
}
