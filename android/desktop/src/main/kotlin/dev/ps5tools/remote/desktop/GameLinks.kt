package dev.ps5tools.remote.desktop

import dev.ps5tools.remote.data.SavedConsole
import java.nio.file.Path
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.launch

data class LinkedConsole(val console: SavedConsole, val link: GameLink)

class GameLinks(private val scope: CoroutineScope, private val store: SettingsFile) {
    private val folders = MutableStateFlow<List<Path>>(emptyList())
    private val linked = MutableStateFlow<List<LinkedConsole>>(emptyList())
    private val jobs = HashMap<String, Pair<String, Job>>()

    val roots: StateFlow<List<Path>> = folders
    val consoles: StateFlow<List<LinkedConsole>> = linked

    fun start() = scope.launch {
        val id = store.computerId()
        combine(store.consoles, store.gameFolders, ::Pair).collect { (consoles, paths) ->
            val changed = folders.value.map(Path::toString) != paths
            folders.value = paths.map(Path::of)
            val wanted = if (paths.isEmpty()) emptyList() else consoles.filter { it.lanIp != null }
            jobs.keys.filter { key -> wanted.none { it.id == key && address(it) == jobs[key]?.first } }.toList().forEach { jobs.remove(it)?.second?.cancel() }
            linked.value = wanted.map { console ->
                linked.value.firstOrNull { it.console.id == console.id && console.id in jobs }?.copy(console = console)
                    ?: LinkedConsole(console, GameLink(console.lanIp.orEmpty(), console.httpPort, id) { folders.value }).also { made ->
                        jobs[console.id] = address(console) to launch { made.link.run() }
                    }
            }
            if (changed) linked.value.forEach { launch { it.link.refresh() } }
        }
    }

    fun add(folder: Path) = scope.launch { store.updateGameFolders { it + folder.toAbsolutePath().normalize().toString() } }

    fun remove(folder: Path) = scope.launch { store.updateGameFolders { it - folder.toString() } }

    private fun address(console: SavedConsole) = "${console.lanIp}:${console.httpPort}"
}
