package dev.ps5tools.remote.desktop

import java.nio.file.Files
import java.nio.file.Path
import java.util.Base64
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class DiscToolTest {
    @get:Rule
    val temp = TemporaryFolder()

    private val network = DiscNetwork("192.0.2.10", "02:00:00:00:00:10", "13.20", listOf("9.00", "13.20"), DiscNetwork.ASK, DiscAddress("192.0.2.10", "255.255.255.0", "192.0.2.1"))

    private val python = if (Host.windows) "python" else "python3"

    private fun tool(code: String, elevate: List<String> = if (Host.windows) emptyList() else listOf("env"), windows: Boolean = false): DiscTool {
        val folder = temp.newFolder().toPath()
        Files.writeString(folder.resolve("fix-disc-drive.py"), "import os, sys, time\n" + code.trimIndent())
        Files.createDirectories(folder.resolve("part"))
        Files.writeString(folder.resolve("part/data"), "x")
        return DiscTool(folder, python, elevate, windows)
    }

    private fun failure(block: suspend () -> Unit): String? = try {
        runBlocking { block() }
        null
    } catch (failure: DiscFailure) {
        failure.key
    }

    @Test
    fun readsProgressLines() {
        assertEquals(DiscStep(25, "discfix.progress.stage1"), DiscStep.parse("@@PROGRESS 25 discfix.progress.stage1\n"))
        assertEquals(null, DiscStep.parse("[1] ASLR bypass"))
    }

    @Test
    fun readsTheNetwork() = runBlocking {
        val found = tool("""
            print('{"ps5_ip":"192.0.2.10","ps5_mac":"02:00:00:00:00:10","firmware":"14.00","firmwares":["13.20"],"iface":"lan0","recommended":{"ip":"192.0.2.10","subnet_mask":"255.255.255.0","gateway":"192.0.2.1","dns":""}}')
        """).network("192.0.2.10")
        assertEquals(network.recommended, found.recommended)
        assertTrue(found.unsupported)
        assertFalse(found.copy(firmware = "").unsupported)
    }

    @Test
    fun aMissingConsoleOrToolIsSaid() {
        val absent = """print('{"ps5_ip":"192.0.2.10","ps5_mac":"","firmware":"","firmwares":[],"recommended":{"ip":"","subnet_mask":"","gateway":""}}')"""
        assertEquals("discfix.error.netinfo", failure { tool(absent).network("192.0.2.10") })
        assertEquals("discfix.error.netinfo", failure { tool("sys.exit(1)").network("192.0.2.10") })
        assertEquals("discfix.error.tools", failure { DiscTool(temp.root.toPath(), python = "/nonexistent/python").network("192.0.2.10") })
    }

    @Test
    fun runsACopyAndCleansUp() = runBlocking {
        val note = temp.root.toPath().resolve("note")
        val steps = mutableListOf<DiscStep>()
        tool("""
            here = os.path.dirname(os.path.abspath(__file__))
            assert open(os.path.join(here, "part", "data")).read() == "x"
            assert os.path.exists(sys.argv[sys.argv.index("--while-exists") + 1])
            assert sys.argv[sys.argv.index("--firmware") + 1] == "9.00"
            open(r"$note", "w").write(here)
            print("@@PROGRESS 5 discfix.progress.ready")
            print("@@PROGRESS 100 discfix.progress.done")
        """).fix(network, "9.00") { steps += it }
        assertEquals(listOf(5, 100), steps.map { it.percent })
        assertFalse(Files.exists(Path.of(Files.readString(note))))
    }

    @Test
    fun saysWhyItStopped() {
        assertEquals("discfix.error.failed", failure { tool("sys.exit(1)").fix(network, "13.20") {} })
        assertEquals("discfix.error.spawn", failure { tool("sys.exit(126)").fix(network, "13.20") {} })
        assertEquals("discfix.error.tools", failure { tool("", elevate = listOf("/nonexistent/pkexec")).fix(network, "13.20") {} })
    }

    @Test
    fun followsAWindowsRunWithRights() = runBlocking {
        assumeTrue(Host.windows)
        val steps = mutableListOf<DiscStep>()
        tool("""
            log = open(sys.argv[sys.argv.index("--log") + 1], "w", buffering=1)
            log.write("@@PROGRESS 5 discfix.progress.ready\n")
            time.sleep(1)
            log.write("@@PROGRESS 100 discfix.progress.done\n")
        """, windows = true).fix(network, "13.20") { steps += it }
        assertEquals(listOf(5, 100), steps.map { it.percent })
        assertEquals("discfix.error.failed", failure { tool("sys.exit(1)", windows = true).fix(network, "13.20") {} })
    }

    @Test
    fun asksWindowsWithSafeQuotes() {
        val command = DiscTool.runAs(listOf("C:\\Program Files\\p.exe", "-B", "C:\\Users\\O'Neil B\\fix.py"))
        val script = String(Base64.getDecoder().decode(command.last()), Charsets.UTF_16LE)
        assertTrue(script, "-FilePath 'C:\\Program Files\\p.exe' -ArgumentList '\"-B\" \"C:\\Users\\O''Neil B\\fix.py\"' -Verb RunAs" in script)
    }

    @Test
    fun anAdministratorIsNotAsked() = runBlocking {
        val steps = mutableListOf<DiscStep>()
        tool("""print("@@PROGRESS 100 discfix.progress.done")""", elevate = listOf("/nonexistent/pkexec"))
            .fix(network.copy(rights = DiscNetwork.ADMIN), "13.20") { steps += it }
        assertEquals(1, steps.size)
    }

    @Test
    fun cancelStopsASilentRun() = runBlocking {
        val note = temp.root.toPath().resolve("stopped")
        val started = CompletableDeferred<Unit>()
        val tool = tool("""
            import signal
            signal.signal(signal.SIGTERM, signal.SIG_IGN)
            alive = sys.argv[sys.argv.index("--while-exists") + 1]
            print("@@PROGRESS 5 discfix.progress.ready", flush=True)
            while os.path.exists(alive):
                time.sleep(0.05)
            open(r"$note", "w").write("yes")
        """)
        val job = launch { tool.fix(network, "13.20") { started.complete(Unit) } }
        withTimeout(20_000) {
            started.await()
            job.cancelAndJoin()
        }
        assertEquals("yes", Files.readString(note))
    }

    @Test
    fun everyStepHasATextInEveryLanguage() {
        for (language in listOf("en", "de", "es", "fr", "ja")) {
            val texts = DiscTexts(language)
            for (key in listOf("starting", "ready", "waiting_boot", "stage1", "leak", "rop", "kaslr", "kernel", "jailbroken", "sending", "done", "failed")) {
                assertTrue(key, texts.has("discfix.progress.$key"))
            }
            assertTrue("14.00" in texts.text("discfix.error.firmware", "fw" to "14.00"))
        }
    }
}
