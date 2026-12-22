package dev.ps5tools.remote.desktop

import dev.ps5tools.remote.BuildConfig
import dev.ps5tools.remote.R
import java.nio.file.Files
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class CommandLineTest {
    @get:Rule
    val folder = TemporaryFolder()

    private val said = mutableListOf<String>()

    private fun run(vararg args: String): Int = runBlocking {
        CommandLine(SettingsFile(folder.root.toPath().resolve("settings.json")), said::add) { null }.run(args.toList())
    }

    @Test
    fun readsEveryCommand() {
        assertEquals(Command.Help, Command.parse(listOf("--help")))
        assertEquals(Command.Scan, Command.parse(listOf("--scan")))
        assertEquals(Command.Pair("192.0.2.1"), Command.parse(listOf("--pair", "192.0.2.1")))
        assertEquals(Command.Wake("192.0.2.1", null), Command.parse(listOf("--wake", "192.0.2.1")))
        assertEquals(Command.Jailbreak("192.0.2.1", "k.json", true), Command.parse(listOf("--yes", "--jailbreak", "192.0.2.1", "--keys", "k.json")))
    }

    @Test
    fun refusesWhatItCannotUse() {
        assertEquals(Command.Unknown("--jailbreak"), Command.parse(listOf("--jailbreak")))
        assertEquals(Command.Unknown("--jailbreak"), Command.parse(listOf("--jailbreak", "ps5.local")))
        assertEquals(Command.Unknown("--wake"), Command.parse(listOf("--pair", "192.0.2.1", "--wake", "192.0.2.1")))
        assertEquals(Command.Unknown("--yes"), Command.parse(listOf("--yes")))
        assertEquals(2, run("--nope"))
        assertTrue(said.size > 5)
    }

    @Test
    fun showsTheVersion() {
        assertEquals(0, run("--version"))
        assertEquals(listOf(BuildConfig.VERSION_NAME), said)
    }

    @Test
    fun jailbreakNeedsKeys() {
        assertEquals(1, run("--jailbreak", "192.0.2.1"))
        val bad = folder.newFile("bad.json").toPath()
        Files.writeString(bad, "{}")
        assertEquals(1, run("--jailbreak", "192.0.2.1", "--keys", bad.toString()))
        assertEquals(listOf(Resources.text(R.string.cli_not_paired), Resources.text(R.string.cli_bad_keys)), said)
    }
}
