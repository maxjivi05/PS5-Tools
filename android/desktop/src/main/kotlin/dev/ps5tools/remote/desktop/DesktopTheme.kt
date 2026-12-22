package dev.ps5tools.remote.desktop

import java.io.IOException
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.flow
import kotlinx.coroutines.flow.flowOn

object DesktopTheme {
    private const val WATCH_MS = 5_000L
    private const val WAIT_MS = 1_000L
    private val SCHEME = Regex("""uint32 (\d)""")
    private val ASK = listOf(
        "gdbus", "call", "--session", "--dest", "org.freedesktop.portal.Desktop", "--object-path", "/org/freedesktop/portal/desktop",
        "--method", "org.freedesktop.portal.Settings.Read", "org.freedesktop.appearance", "color-scheme",
    )

    fun isDark(answer: String): Boolean = SCHEME.find(answer)?.groupValues?.get(1) == "1"

    fun read(): Boolean = try {
        val process = ProcessBuilder(ASK).redirectError(ProcessBuilder.Redirect.DISCARD).start()
        if (process.waitFor(WAIT_MS, TimeUnit.MILLISECONDS)) {
            isDark(process.inputStream.use { it.readBytes() }.decodeToString())
        } else {
            process.destroy()
            false
        }
    } catch (_: IOException) {
        false
    }

    val dark: Flow<Boolean> = flow {
        while (true) {
            delay(WATCH_MS)
            emit(read())
        }
    }.flowOn(Dispatchers.IO)
}
