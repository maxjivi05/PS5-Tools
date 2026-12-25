package dev.ps5tools.remote.desktop

import dev.ps5tools.remote.data.appJson
import java.io.IOException
import java.nio.file.Files
import java.nio.file.Path
import java.util.Base64
import java.util.Comparator
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

@Serializable
data class DiscAddress(val ip: String, @SerialName("subnet_mask") val mask: String, val gateway: String)

@Serializable
data class DiscNetwork(
    @SerialName("ps5_ip") val ip: String,
    @SerialName("ps5_mac") val mac: String,
    val firmware: String,
    val firmwares: List<String>,
    val rights: String = ASK,
    val recommended: DiscAddress,
) {
    val unsupported: Boolean get() = firmware.isNotEmpty() && firmware !in firmwares

    companion object {
        const val ADMIN = "admin"
        const val ASK = "ask"
        const val MISSING = "missing"
    }
}

data class DiscStep(val percent: Int, val key: String) {
    companion object {
        private val LINE = Regex("""@@PROGRESS (\d+) (\S+)""")

        fun parse(line: String): DiscStep? = LINE.matchEntire(line.trim())?.let { DiscStep(it.groupValues[1].toInt(), it.groupValues[2]) }
    }
}

class DiscFailure(val key: String) : Exception(key)

class DiscTool(private val source: Path, private val python: String = "python3", private val elevate: List<String> = listOf("pkexec"), private val windows: Boolean = Host.windows) {
    suspend fun network(ip: String): DiscNetwork = withContext(Dispatchers.IO) {
        val process = start(listOf(python, "-B", source.resolve(SCRIPT).toString(), "--netinfo", "--ps5-ip", ip), ProcessBuilder.Redirect.DISCARD)
        val text = process.inputStream.bufferedReader().readText()
        if (!process.waitFor(WAIT_S, TimeUnit.SECONDS) || process.exitValue() != 0) throw DiscFailure("discfix.error.netinfo")
        try {
            appJson.decodeFromString(DiscNetwork.serializer(), text).also { if (it.mac.isEmpty()) throw DiscFailure("discfix.error.netinfo") }
        } catch (_: IllegalArgumentException) {
            throw DiscFailure("discfix.error.netinfo")
        }
    }

    suspend fun fix(network: DiscNetwork, firmware: String, onStep: (DiscStep) -> Unit) = withContext(Dispatchers.IO) {
        val folder = Files.createTempDirectory("ps5-tools-disc")
        val alive = folder.resolve("running")
        val leave = Thread { Files.deleteIfExists(alive) }
        Runtime.getRuntime().addShutdownHook(leave)
        try {
            copy(folder)
            Files.createFile(alive)
            val log = folder.resolve("log")
            val command = listOf(
                python, "-B", folder.resolve(SCRIPT).toString(), "--no-prompt", "--while-exists", alive.toString(),
                "--ps5-ip", network.ip, "--mac", network.mac, "--firmware", firmware,
            )
            val process = start(
                when {
                    network.rights == DiscNetwork.ADMIN -> command
                    windows -> runAs(command + listOf("--log", log.toString()))
                    else -> elevate + command
                },
                null,
            )
            val onLine = { line: String -> DiscStep.parse(line)?.let(onStep) ?: println(line) }
            val stop = launch(start = CoroutineStart.UNDISPATCHED) {
                try {
                    awaitCancellation()
                } finally {
                    Files.deleteIfExists(alive)
                    if (!Host.windows) process.destroy()
                }
            }
            if (windows && network.rights != DiscNetwork.ADMIN) follow(log, process, onLine)
            process.inputStream.bufferedReader().useLines { lines -> lines.forEach(onLine) }
            val code = process.waitFor()
            ensureActive()
            stop.cancelAndJoin()
            if (code != 0) throw DiscFailure(if (code == DISMISSED || code == REFUSED) "discfix.error.spawn" else "discfix.error.failed")
        } finally {
            Runtime.getRuntime().removeShutdownHook(leave)
            remove(folder)
        }
    }

    private fun start(command: List<String>, errors: ProcessBuilder.Redirect?): Process = try {
        ProcessBuilder(command).apply { if (errors != null) redirectError(errors) else redirectErrorStream(true) }.start().also { it.outputStream.close() }
    } catch (_: IOException) {
        throw DiscFailure("discfix.error.tools")
    }

    private fun copy(folder: Path) = Files.walk(source).use { files ->
        files.filter { it != source }.forEach { Files.copy(it, folder.resolve(source.relativize(it).toString())) }
    }

    private fun remove(folder: Path) = Files.walk(folder).use { files ->
        files.sorted(Comparator.reverseOrder()).forEach(Files::deleteIfExists)
    }

    private fun follow(log: Path, process: Process, onLine: (String) -> Unit) {
        var seen = 0
        do {
            val ended = process.waitFor(FOLLOW_MS, TimeUnit.MILLISECONDS)
            val text = if (Files.exists(log)) Files.readAllBytes(log).decodeToString() else ""
            val lines = text.substringBeforeLast('\n', "").lines().filter { it.isNotBlank() }
            lines.drop(seen).forEach(onLine)
            seen = lines.size
        } while (!ended)
    }

    companion object {
        private const val SCRIPT = "fix-disc-drive.py"
        private const val WAIT_S = 15L
        private const val FOLLOW_MS = 250L
        private const val DISMISSED = 126
        private const val REFUSED = 127

        fun bundled(): DiscTool? = System.getProperty("compose.application.resources.dir")?.let { Path.of(it) }
            ?.takeIf { Files.isRegularFile(it.resolve("disc-fix").resolve(SCRIPT)) }
            ?.let { DiscTool(it.resolve("disc-fix"), if (Host.windows) it.resolve("python").resolve("python.exe").toString() else "python3") }

        fun runAs(command: List<String>): List<String> {
            val quote = { text: String -> "'" + text.replace("'", "''") + "'" }
            val arguments = command.drop(1).joinToString(" ") { "\"$it\"" }
            val script = "try { \$p = Start-Process -FilePath ${quote(command.first())} -ArgumentList ${quote(arguments)} -Verb RunAs -WindowStyle Hidden -Wait -PassThru; " +
                "exit \$p.ExitCode } catch { exit $DISMISSED }"
            val encoded = Base64.getEncoder().encodeToString(script.toByteArray(Charsets.UTF_16LE))
            return listOf("powershell", "-NoProfile", "-NonInteractive", "-EncodedCommand", encoded)
        }
    }
}
