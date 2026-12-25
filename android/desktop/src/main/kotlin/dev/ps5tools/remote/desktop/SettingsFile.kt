package dev.ps5tools.remote.desktop

import dev.ps5tools.remote.data.ConsoleStore
import dev.ps5tools.remote.data.SavedConsole
import dev.ps5tools.remote.data.appJson
import java.io.IOException
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.StandardCopyOption.ATOMIC_MOVE
import java.nio.file.StandardCopyOption.REPLACE_EXISTING
import java.nio.file.attribute.FileAttribute
import java.nio.file.attribute.PosixFilePermissions
import java.util.UUID
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.serialization.Serializable

@Serializable
data class Settings(
    val consoles: List<SavedConsole> = emptyList(),
    val onboarded: Boolean = false,
    val gameFolders: List<String> = emptyList(),
    val computerId: String = "",
)

class SettingsFile(private val file: Path) : ConsoleStore {
    private val lock = Mutex()
    private val state = MutableStateFlow(read())

    override val consoles: Flow<List<SavedConsole>> = state.map { it.consoles }
    override val onboarded: Flow<Boolean> = state.map { it.onboarded }

    val gameFolders: Flow<List<String>> = state.map { it.gameFolders }

    suspend fun updateGameFolders(change: (List<String>) -> List<String>) = update { it.copy(gameFolders = change(it.gameFolders).distinct()) }

    suspend fun computerId(): String {
        if (state.value.computerId.isEmpty()) update { if (it.computerId.isEmpty()) it.copy(computerId = UUID.randomUUID().toString()) else it }
        return state.value.computerId
    }

    override suspend fun setOnboarded() = update { it.copy(onboarded = true) }

    override suspend fun updateConsoles(change: (List<SavedConsole>) -> List<SavedConsole>) = update { it.copy(consoles = change(it.consoles)) }

    private suspend fun update(change: (Settings) -> Settings) = lock.withLock {
        withContext(Dispatchers.IO) {
            val next = change(read())
            write(next)
            state.value = next
        }
    }

    private fun read(): Settings = try {
        appJson.decodeFromString(Settings.serializer(), Files.readString(file))
    } catch (_: IOException) {
        Settings()
    } catch (_: IllegalArgumentException) {
        Settings()
    }

    private fun write(settings: Settings) {
        val folder = file.toAbsolutePath().parent
        Files.createDirectories(folder, *mode("rwx------"))
        val part = Files.createTempFile(folder, "settings", ".part", *mode("rw-------"))
        try {
            Files.writeString(part, appJson.encodeToString(Settings.serializer(), settings))
            Files.move(part, file, ATOMIC_MOVE, REPLACE_EXISTING)
        } finally {
            Files.deleteIfExists(part)
        }
    }

    private fun mode(text: String): Array<FileAttribute<*>> =
        if (Host.windows) emptyArray() else arrayOf(PosixFilePermissions.asFileAttribute(PosixFilePermissions.fromString(text)))

    companion object {
        fun path(env: (String) -> String?, windows: Boolean = Host.windows): Path {
            if (windows) return Path.of(env("APPDATA") ?: System.getProperty("user.home")).resolve("PS5-Tools Remote").resolve("settings.json")
            val base = env("XDG_CONFIG_HOME")?.let(Path::of)?.takeIf { it.isAbsolute } ?: Path.of(env("HOME") ?: System.getProperty("user.home"), ".config")
            return base.resolve("ps5-tools-remote").resolve("settings.json")
        }
    }
}
