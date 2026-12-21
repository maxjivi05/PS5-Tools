package dev.ps5tools.remote.ui

import android.net.Uri
import android.webkit.CookieManager
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import dev.ps5tools.remote.App
import dev.ps5tools.remote.data.ConsoleLossless
import dev.ps5tools.remote.data.ConsoleLosslessError
import dev.ps5tools.remote.data.ConsoleLosslessReply
import dev.ps5tools.remote.data.ConsoleLosslessState
import dev.ps5tools.remote.data.ConsoleProbe
import dev.ps5tools.remote.data.LosslessState
import dev.ps5tools.remote.data.RoutePlanner
import dev.ps5tools.remote.data.SavedConsole
import java.io.InputStream
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

data class ConsoleLosslessUi(
    val id: String,
    val name: String,
    val state: ConsoleLosslessState,
    val progress: Float? = null,
    val busy: Boolean = false,
    val error: ConsoleLosslessError? = null,
)

class LosslessViewModel(private val app: App) : ViewModel() {
    val file: StateFlow<LosslessState> = app.lossless.state
    private val _consoles = MutableStateFlow(emptyList<ConsoleLosslessUi>())
    val consoles: StateFlow<List<ConsoleLosslessUi>> = _consoles.asStateFlow()
    private val clients = mutableMapOf<String, ConsoleLossless>()
    private var picked: Uri? = null
    private var sending: Job? = null

    init {
        viewModelScope.launch {
            app.store.consoles.first().forEach { console -> launch { find(console) } }
        }
    }

    fun import(uri: Uri): Job = viewModelScope.launch {
        app.lossless.import(app.contentResolver, uri).join()
        picked = uri.takeIf { file.value.ready && file.value.problem == null }
    }

    fun cancelImport() = app.lossless.cancel()

    fun remove() {
        picked = null
        app.lossless.remove()
    }

    fun canSend() = picked != null

    fun importAndSend(id: String, uri: Uri) {
        viewModelScope.launch {
            import(uri).join()
            send(id)
        }
    }

    fun send(id: String) {
        val uri = picked ?: return
        val client = clients[id] ?: return
        if (sending?.isActive == true) return
        sending = viewModelScope.launch {
            change(id) { it.copy(progress = 0f, busy = true, error = null) }
            try {
                val size = withContext(Dispatchers.IO) { size(uri) }
                settle(id, client.send(size, { open(uri) }) { sent -> change(id) { it.copy(progress = sent) } })
            } catch (e: CancellationException) {
                change(id) { it.copy(progress = null, busy = false) }
                throw e
            }
        }
    }

    fun cancelSend() {
        sending?.cancel()
    }

    fun removeFrom(id: String) {
        val client = clients[id] ?: return
        viewModelScope.launch {
            change(id) { it.copy(busy = true, error = null) }
            settle(id, client.remove())
        }
    }

    private suspend fun find(console: SavedConsole) {
        val route = RoutePlanner.lan(console) ?: return
        if (ConsoleProbe.discover(route.host, route.port, PROBE_MS) == null) return
        val client = ConsoleLossless(route.host, route.port) {
            runCatching { CookieManager.getInstance().getCookie(route.baseUrl) }.getOrNull()
        }
        val reply = client.state()
        if (reply is ConsoleLosslessReply.Unsupported) return
        clients[console.id] = client
        _consoles.update { it + ConsoleLosslessUi(console.id, console.name, ConsoleLosslessState()) }
        settle(console.id, reply)
    }

    private fun settle(id: String, reply: ConsoleLosslessReply) = when (reply) {
        is ConsoleLosslessReply.Known -> change(id) { it.copy(state = reply.state, progress = null, busy = false, error = null) }
        is ConsoleLosslessReply.Refused -> change(id) { it.copy(progress = null, busy = false, error = reply.error) }
        ConsoleLosslessReply.Unsupported -> _consoles.update { list -> list.filterNot { it.id == id } }
    }

    private fun change(id: String, how: (ConsoleLosslessUi) -> ConsoleLosslessUi) =
        _consoles.update { list -> list.map { if (it.id == id) how(it) else it } }

    private fun open(uri: Uri): InputStream? = try {
        app.contentResolver.openInputStream(uri)
    } catch (_: SecurityException) {
        null
    }

    private fun size(uri: Uri): Long = runCatching {
        app.contentResolver.openAssetFileDescriptor(uri, "r")?.use { it.length }
    }.getOrNull() ?: 0

    private companion object {
        const val PROBE_MS = 1_500
    }
}
