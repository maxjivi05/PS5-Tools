package dev.ps5tools.remote.desktop

import androidx.annotation.StringRes
import dev.ps5tools.remote.BuildConfig
import dev.ps5tools.remote.R
import dev.ps5tools.remote.data.ConsoleProbe
import dev.ps5tools.remote.data.ConsoleStore
import dev.ps5tools.remote.data.DEFAULT_HTTP_PORT
import dev.ps5tools.remote.data.InstallResult
import dev.ps5tools.remote.data.Installer
import dev.ps5tools.remote.data.Jailbreak
import dev.ps5tools.remote.data.JailbreakResult
import dev.ps5tools.remote.data.JailbreakRun
import dev.ps5tools.remote.data.LanConsole
import dev.ps5tools.remote.data.LanScanner
import dev.ps5tools.remote.data.PairResult
import dev.ps5tools.remote.data.PayloadBundle
import dev.ps5tools.remote.data.RemotePlay
import dev.ps5tools.remote.data.RpKeys
import dev.ps5tools.remote.data.appJson
import dev.ps5tools.remote.play.FramePilot
import dev.ps5tools.remote.tailnet.Ipv4
import dev.ps5tools.remote.ui.ConsoleHome
import dev.ps5tools.remote.ui.HomeList
import dev.ps5tools.remote.ui.NetworkRow
import dev.ps5tools.remote.ui.installStepLabel
import dev.ps5tools.remote.ui.stageLabel
import java.io.File
import java.io.IOException
import java.util.concurrent.ConcurrentHashMap
import kotlinx.coroutines.flow.first

sealed interface Command {
    data object Help : Command
    data object Version : Command
    data object Scan : Command
    data class Pair(val ip: String) : Command
    data class Wake(val ip: String, val keys: String?) : Command
    data class Jailbreak(val ip: String, val keys: String?, val yes: Boolean) : Command
    data class Unknown(val option: String) : Command

    companion object {
        fun parse(args: List<String>): Command {
            val rest = ArrayDeque(args)
            var action: String? = null
            var ip: String? = null
            var keys: String? = null
            var yes = false
            while (rest.isNotEmpty()) {
                when (val arg = rest.removeFirst()) {
                    CommandLine.HELP, "-h", "--version", "--scan" -> action = action ?: arg
                    "--pair", "--wake", "--jailbreak" -> {
                        if (action != null) return Unknown(arg)
                        action = arg
                        ip = rest.removeFirstOrNull()?.takeIf(::isAddress) ?: return Unknown(arg)
                    }
                    "--keys" -> keys = rest.removeFirstOrNull() ?: return Unknown(arg)
                    "--yes" -> yes = true
                    else -> return Unknown(arg)
                }
            }
            return when (action) {
                CommandLine.HELP, "-h" -> Help
                "--version" -> Version
                "--scan" -> Scan
                "--pair" -> Pair(ip!!)
                "--wake" -> Wake(ip!!, keys)
                "--jailbreak" -> Jailbreak(ip!!, keys, yes)
                else -> Unknown(args.firstOrNull().orEmpty())
            }
        }

        private fun isAddress(text: String): Boolean = Ipv4.isLiteral(text)
    }
}

class CommandLine(private val store: ConsoleStore, private val say: (String) -> Unit, private val answer: () -> String?) {
    suspend fun run(args: List<String>): Int = when (val command = Command.parse(args)) {
        Command.Help -> OK.also { help() }
        Command.Version -> OK.also { say(BuildConfig.VERSION_NAME) }
        Command.Scan -> scan()
        is Command.Pair -> pair(command.ip)
        is Command.Wake -> withKeys(command.ip, command.keys) { wake(command.ip, it) }
        is Command.Jailbreak -> withKeys(command.ip, command.keys) { jailbreak(command.ip, it, command.yes) }
        is Command.Unknown -> BAD_USAGE.also {
            say(Resources.text(R.string.cli_unknown, command.option))
            help()
        }
    }

    private fun help() {
        say(Resources.text(R.string.app_name) + " " + BuildConfig.VERSION_NAME)
        OPTIONS.forEach { (option, text) -> say("  " + option.padEnd(20) + Resources.text(text)) }
    }

    private fun fail(@StringRes message: Int): Int {
        say(Resources.text(message))
        return FAILED
    }

    private suspend fun scan(): Int {
        val link = DesktopNetwork.localLink() ?: return fail(R.string.lan_no_wifi)
        val found = ConcurrentHashMap<String, LanConsole>()
        LanScanner.scan(link, BuildConfig.VERSION_NAME) { found.merge(it.ip, it, LanConsole::merge) }
        if (found.isEmpty()) return fail(R.string.lan_empty)
        found.values.sortedBy { it.ip }.forEach { console ->
            say("${console.ip}  ${console.label}  ${Resources.text(if (console.asleep) R.string.reach_rest else console.stateLabel())}".trimEnd())
        }
        return OK
    }

    @StringRes
    private fun LanConsole.stateLabel(): Int = when {
        info != null -> R.string.setup_done_title
        jailbroken -> R.string.lan_state_loader
        else -> R.string.lan_state_no_loader
    }

    private suspend fun pair(ip: String): Int {
        val info = ConsoleProbe.discover(ip, DEFAULT_HTTP_PORT) ?: return fail(R.string.error_offline)
        say(Resources.text(R.string.link_pairing))
        return when (val result = RemotePlay.pair(ip, info.port)) {
            is PairResult.Failed -> fail(ConsoleHome.pairMessage(result.reason))
            is PairResult.Paired -> {
                store.savePairing(store.saveLan(ip, info), result.keys, ip)
                say(Resources.text(R.string.link_paired))
                OK
            }
        }
    }

    private suspend fun withKeys(ip: String, file: String?, use: suspend (RpKeys) -> Int): Int {
        val keys = if (file != null) readKeys(file) else store.consoles.first().firstOrNull { it.lanIp == ip }?.rp
        return if (keys == null) fail(if (file != null) R.string.cli_bad_keys else R.string.cli_not_paired) else use(keys)
    }

    private fun readKeys(path: String): RpKeys? = try {
        appJson.decodeFromString(RpKeys.serializer(), File(path).readText())
    } catch (_: IOException) {
        null
    } catch (_: IllegalArgumentException) {
        null
    }

    private suspend fun wake(ip: String, keys: RpKeys): Int {
        say(Resources.text(R.string.link_waking))
        val until = System.currentTimeMillis() + ConsoleHome.WAKE_MS
        while (System.currentTimeMillis() < until) {
            RemotePlay.wake(ip, keys)
            if (RemotePlay.awaitAwake(ip, ConsoleHome.WAKE_RETRY_MS)) return OK.also { say(Resources.text(R.string.state_running)) }
        }
        return fail(R.string.wake_timeout)
    }

    private suspend fun jailbreak(ip: String, keys: RpKeys, yes: Boolean): Int {
        val payload = loadPayload() ?: return fail(R.string.install_error_bundle)
        val firmware = RemotePlay.probe(ip)?.firmware
        if (firmware != null && HomeList.jailbreakRange.offer(firmware, paired = true) == Jailbreak.MANUAL) return fail(R.string.jailbreak_manual)
        val port = store.consoles.first().firstOrNull { it.lanIp == ip }?.httpPort ?: DEFAULT_HTTP_PORT
        val pilot = FramePilot(ip, port, keys, payload.icon) { if (!yes) confirmRest() }
        val result = try {
            JailbreakRun(pilot) { say(Resources.text(stageLabel(ConsoleHome.jailbreakStage(it)))) }.run()
        } catch (_: Declined) {
            return FAILED
        }
        return when (result) {
            is JailbreakResult.Failed -> fail(ConsoleHome.jailbreakMessage(result.reason))
            JailbreakResult.LoaderUp -> install(ip, payload)
            JailbreakResult.ToolsUp -> OK.also { say(Resources.text(R.string.setup_done_title)) }
        }
    }

    private class Declined : Exception()

    private fun confirmRest() {
        say(Resources.text(R.string.jailbreak_rest_warning))
        say(Resources.text(R.string.jailbreak_continue) + "? [y/N]")
        if (answer()?.trim()?.lowercase() != "y") throw Declined()
    }

    private suspend fun install(ip: String, payload: PayloadBundle): Int =
        when (val result = Installer.install(ip, payload, null, viaPldmgr = false) { say(Resources.text(installStepLabel(it))) }) {
            is InstallResult.Failed -> fail(result.message)
            is InstallResult.Done -> {
                val row = NetworkRow(LanConsole(ip, info = result.info), autoloadMissed = !result.autoload, tileMissed = !result.tile)
                say(Resources.text(row.note ?: R.string.install_done))
                OK
            }
        }

    companion object {
        const val HELP = "--help"
        private const val OK = 0
        private const val FAILED = 1
        private const val BAD_USAGE = 2
        private val OPTIONS = listOf(
            "--scan" to R.string.cli_scan,
            "--pair IP" to R.string.cli_pair,
            "--jailbreak IP" to R.string.cli_jailbreak,
            "--wake IP" to R.string.cli_wake,
            "--keys FILE" to R.string.cli_keys,
            "--yes" to R.string.cli_yes,
            "--version" to R.string.cli_version,
            HELP to R.string.cli_help,
        )
    }
}
