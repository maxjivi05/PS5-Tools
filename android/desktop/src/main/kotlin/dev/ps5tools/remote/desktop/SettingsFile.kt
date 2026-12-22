package dev.ps5tools.remote.desktop

import dev.ps5tools.remote.data.ConsoleStore
import dev.ps5tools.remote.data.SavedConsole
import dev.ps5tools.remote.data.appJson
import java.io.IOException
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.StandardCopyOption.ATOMIC_MOVE
import java.nio.file.StandardCopyOption.REPLACE_EXISTING
import java.nio.file.attribute.PosixFilePermissions
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.serialization.Serializable

@Serializable
data class Settings(val consoles: List<SavedConsole> = emptyList(), val onboarded: Boolean = false)

class SettingsFile(private val file: Path) : ConsoleStore {
    private val lock = Mutex()
    private val state = MutableStateFlow(read())
    private var unsaved = false

    override val consoles: Flow<List<SavedConsole>> = state.map { it.consoles }
    override val onboarded: Flow<Boolean> = state.map { it.onboarded }

    override suspend fun setOnboarded() = update { it.copy(onboarded = true) }

    override suspend fun updateConsoles(change: (List<SavedConsole>) -> List<SavedConsole>) = update { it.copy(consoles = change(it.consoles)) }

    private suspend fun update(change: (Settings) -> Settings) = lock.withLock {
        withContext(Dispatchers.IO) {
            val next = change(if (unsaved) state.value else read())
            unsaved = try {
                write(next)
                false
            } catch (e: IOException) {
                System.err.println("settings not saved: $e")
                true
            }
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
        Files.createDirectories(folder, PosixFilePermissions.asFileAttribute(PosixFilePermissions.fromString("rwx------")))
        val part = Files.createTempFile(folder, "settings", ".part", PosixFilePermissions.asFileAttribute(PosixFilePermissions.fromString("rw-------")))
        try {
            Files.writeString(part, appJson.encodeToString(Settings.serializer(), settings))
            Files.move(part, file, ATOMIC_MOVE, REPLACE_EXISTING)
        } finally {
            Files.deleteIfExists(part)
        }
    }

    companion object {
        fun path(env: (String) -> String?): Path {
            val base = env("XDG_CONFIG_HOME")?.let(Path::of)?.takeIf { it.isAbsolute } ?: Path.of(env("HOME") ?: System.getProperty("user.home"), ".config")
            return base.resolve("ps5-tools-remote").resolve("settings.json")
        }
    }
}
