package dev.ps5tools.remote.data

import dev.ps5tools.remote.play.Frames
import dev.ps5tools.remote.play.Frames.button
import dev.ps5tools.remote.play.Frames.fill
import dev.ps5tools.remote.play.Frames.icon
import dev.ps5tools.remote.play.NativeButton
import dev.ps5tools.remote.play.Screen
import dev.ps5tools.remote.play.ScreenMatch
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class JailbreakRunTest {
    private enum class Page { GAME, GAMES, MEDIA, LAUNCHER, EXPLOIT }

    private inner class Console : JailbreakPort {
        var clock = 0L
        var power = Power.AWAKE
        var signedIn = true
        var wakes = true
        var rests = true
        var toolsAt = Long.MAX_VALUE
        var loaderAt = Long.MAX_VALUE
        var rejects = ArrayDeque<String>()
        var always: String? = null
        var tiles = 5
        var mine = 1
        var start = 1
        var opens = true
        var hasButton = true
        var works = 1
        var dark = false
        var bootsJailbroken = false
        var onRestAsked: suspend () -> Unit = {}
        var selected = 0
        var page = Page.GAME
        var connected = false
        var connects = 0
        var asked = 0
        var restCalls = 0
        var closes = 0
        val pressed = mutableListOf<Int>()
        val crossOn = mutableListOf<Page>()
        private var lastProbeLost = false
        var flakyProbe = false

        override suspend fun power(): Power {
            if (flakyProbe && !lastProbeLost) {
                lastProbeLost = true
                return Power.UNREACHABLE
            }
            return power
        }

        override suspend fun toolsUp() = clock >= toolsAt

        override suspend fun loaderUp() = clock >= loaderAt

        override suspend fun wake() {
            if (!wakes) return
            power = Power.AWAKE
            signedIn = signedIn || restCalls > 0
            if (bootsJailbroken) toolsAt = clock + 12_000
        }

        override suspend fun rest(): Boolean {
            restCalls++
            if (rests) power = Power.REST
            return rests
        }

        override suspend fun confirmRest() {
            asked++
            onRestAsked()
        }

        override suspend fun connect(): String? {
            connects++
            always?.let { return it }
            rejects.removeFirstOrNull()?.let { return it }
            if (!signedIn) return "session"
            connected = true
            return null
        }

        override suspend fun press(button: Int, holdMs: Long) {
            assertTrue(connected)
            clock += holdMs
            pressed += button
            when (button) {
                NativeButton.PS -> if (holdMs >= 1_000) page = Page.GAMES
                NativeButton.R1 -> if (page == Page.GAMES) {
                    page = Page.MEDIA
                    selected = start
                }
                NativeButton.LEFT -> selected = (selected - 1).coerceAtLeast(0)
                NativeButton.RIGHT -> selected = (selected + 1).coerceAtMost(tiles - 1)
                NativeButton.CROSS -> {
                    crossOn += page
                    if (page == Page.MEDIA && opens) page = Page.LAUNCHER
                    else if (page == Page.LAUNCHER && --works == 0) {
                        page = Page.EXPLOIT
                        loaderAt = minOf(loaderAt, clock + 2_000)
                    }
                }
            }
        }

        override suspend fun screen(): Screen? {
            if (dark || !connected) return null
            return match.read(picture())
        }

        private fun picture() = when (page) {
            Page.MEDIA -> Frames.blank().also { p ->
                for (i in 0 until tiles) {
                    val at = i - selected
                    val left = if (at <= 0) 115 + at * 76 else 239 + (at - 1) * 76
                    val size = if (at == 0) 112 else 70
                    if (left < 0 || left + size > p.width) continue
                    if (i == mine) p.icon(left, 84, size) else p.fill(left, 84, left + size, 84 + size) { x, _ -> if (x * (i + 2) / size % 2 == 0) 0xd04020 else 0x20a040 }
                }
            }
            Page.LAUNCHER -> Frames.blank().icon(597, 264, 86).also { if (hasButton) it.button() }
            else -> Frames.blank()
        }

        override suspend fun disconnect() {
            closes++
            connected = false
        }

        override suspend fun sleep(ms: Long) {
            clock += ms
        }

        override fun now() = clock
    }

    private val match = ScreenMatch(Frames.icon)
    private val stages = mutableListOf<JailbreakStage>()

    private fun Console.run(): JailbreakResult = runBlocking { JailbreakRun(this@run) { stages += it }.run() }.also {
        assertFalse(connected)
        assertTrue(closes > 0)
    }

    private fun Console.failsWith(reason: JailbreakFailure) {
        assertEquals(JailbreakResult.Failed(reason), run())
    }

    @Test
    fun runningToolsOrLoaderNeedNothing() {
        val tools = Console().apply { toolsAt = 0 }
        assertEquals(JailbreakResult.ToolsUp, tools.run())
        val loader = Console().apply { loaderAt = 0 }
        assertEquals(JailbreakResult.LoaderUp, loader.run())
        assertEquals(0, tools.connects + loader.connects)
    }

    @Test
    fun toolsThatFollowTheLoaderAreAwaited() {
        assertEquals(JailbreakResult.ToolsUp, Console().apply { loaderAt = 0; toolsAt = 4_000 }.run())
    }

    @Test
    fun awakeConsoleIsJailbrokenFromItsTile() {
        val c = Console()
        assertEquals(JailbreakResult.LoaderUp, c.run())
        assertEquals(listOf(NativeButton.PS, NativeButton.L1, NativeButton.R1, NativeButton.CROSS, NativeButton.CROSS), c.pressed)
        assertEquals(listOf(Page.MEDIA, Page.LAUNCHER), c.crossOn)
        assertEquals(listOf(JailbreakStage.CONNECTING, JailbreakStage.FINDING, JailbreakStage.STARTING, JailbreakStage.JAILBREAKING), stages)
        assertEquals(0, c.restCalls)
    }

    @Test
    fun consoleRestedWhileJailbrokenComesBackByItself() {
        val c = Console().apply { power = Power.REST; bootsJailbroken = true }
        assertEquals(JailbreakResult.ToolsUp, c.run())
        assertEquals(0, c.connects)
        assertEquals(listOf(JailbreakStage.WAKING), stages)
    }

    @Test
    fun restingConsoleIsWokenThenJailbroken() {
        val c = Console().apply { power = Power.REST }
        assertEquals(JailbreakResult.LoaderUp, c.run())
        assertEquals(1, c.connects)
    }

    @Test
    fun oneLostProbeIsNotAnUnreachableConsole() {
        assertEquals(JailbreakResult.LoaderUp, Console().apply { flakyProbe = true }.run())
        Console().apply { power = Power.UNREACHABLE }.failsWith(JailbreakFailure.UNREACHABLE)
    }

    @Test
    fun consoleThatNeverWakesIsReported() {
        Console().apply { power = Power.REST; wakes = false }.failsWith(JailbreakFailure.NO_WAKE)
    }

    @Test
    fun coldBootIsRestedAndWokenToSignIn() {
        val c = Console().apply { signedIn = false }
        assertEquals(JailbreakResult.LoaderUp, c.run())
        assertEquals(listOf(1, 1, 2), listOf(c.asked, c.restCalls, c.connects))
        assertEquals(listOf(JailbreakStage.CONNECTING, JailbreakStage.RESTING, JailbreakStage.WAKING, JailbreakStage.CONNECTING), stages.take(4))
    }

    @Test
    fun consoleIsRestedOnlyOnce() {
        val c = Console().apply { always = "session" }
        c.failsWith(JailbreakFailure.NOT_SIGNED_IN)
        assertEquals(1, c.restCalls)
    }

    @Test
    fun restThatDoesNotHappenIsReported() {
        val c = Console().apply { signedIn = false; rests = false }
        c.failsWith(JailbreakFailure.NO_REST)
        assertEquals(2, c.restCalls)
    }

    @Test
    fun remotePlayThatIsNotReadyYetIsRetried() {
        val c = Console().apply { rejects = ArrayDeque(listOf("80108bff", "net")) }
        assertEquals(JailbreakResult.LoaderUp, c.run())
        assertEquals(3, c.connects)
        val never = Console().apply { always = "80108bff" }
        never.failsWith(JailbreakFailure.NO_STREAM)
        assertEquals(JailbreakRun.CONNECT_TRIES, never.connects)
    }

    @Test
    fun refusalsThatCannotHealStopAtOnce() {
        for ((reason, failure) in mapOf("80108b10" to JailbreakFailure.IN_USE, "login_pin" to JailbreakFailure.LOGIN_PIN, "decoder" to JailbreakFailure.NO_DECODER)) {
            val c = Console().apply { always = reason }
            c.failsWith(failure)
            assertEquals(1, c.connects)
        }
    }

    @Test
    fun toolsThatComeUpBetweenTriesEndTheRun() {
        assertEquals(JailbreakResult.ToolsUp, Console().apply { always = "net"; toolsAt = 10_000 }.run())
    }

    @Test
    fun tileIsFoundOnEitherSide() {
        for ((start, mine) in listOf(0 to 4, 4 to 0, 3 to 1, 1 to 3)) {
            val c = Console().apply { this.start = start; this.mine = mine }
            assertEquals(JailbreakResult.LoaderUp, c.run())
            assertEquals(listOf(Page.MEDIA, Page.LAUNCHER), c.crossOn)
        }
    }

    @Test
    fun nothingIsPressedWithoutOurTile() {
        val c = Console().apply { mine = -1 }
        c.failsWith(JailbreakFailure.NO_TILE)
        assertTrue(c.crossOn.isEmpty())
        assertTrue(c.pressed.size < 20)
        val endless = Console().apply { mine = -1; tiles = 500; start = 250 }
        endless.failsWith(JailbreakFailure.NO_TILE)
        assertTrue(endless.crossOn.isEmpty())
        assertEquals(2 * JailbreakRun.MOVES + 3, endless.pressed.size)
    }

    @Test
    fun noPictureStopsTheRun() {
        val c = Console().apply { dark = true }
        c.failsWith(JailbreakFailure.NO_PICTURE)
        assertTrue(c.crossOn.isEmpty())
    }

    @Test
    fun launcherWithoutItsButtonIsNotPressed() {
        val closed = Console().apply { opens = false }
        closed.failsWith(JailbreakFailure.NO_PAGE)
        assertEquals(listOf(Page.MEDIA), closed.crossOn)
        val unready = Console().apply { hasButton = false }
        unready.failsWith(JailbreakFailure.NO_PAGE)
        assertEquals(listOf(Page.MEDIA), unready.crossOn)
    }

    @Test
    fun buttonIsPressedAgainAtMostTwice() {
        assertEquals(JailbreakResult.LoaderUp, Console().apply { works = 3 }.run())
        val never = Console().apply { works = 9 }
        never.failsWith(JailbreakFailure.NOT_STARTED)
        assertEquals(3, never.crossOn.count { it == Page.LAUNCHER })
    }

    @Test
    fun exploitThatNeverOpensThePortsTimesOut() {
        val c = Console().apply { loaderAt = Long.MAX_VALUE - 1 }
        c.works = 1
        val stuck = object : JailbreakPort by c {
            override suspend fun loaderUp() = false
        }
        assertEquals(JailbreakResult.Failed(JailbreakFailure.NOT_STARTED), runBlocking { JailbreakRun(stuck) {}.run() })
        assertEquals(1, c.crossOn.count { it == Page.LAUNCHER })
        assertFalse(c.connected)
    }

    @Test
    fun cancellingClosesTheStream() = runBlocking {
        val asked = CompletableDeferred<Unit>()
        val c = Console().apply {
            signedIn = false
            onRestAsked = {
                asked.complete(Unit)
                CompletableDeferred<Unit>().await()
            }
        }
        var cancelled = false
        val job = launch(Dispatchers.Default, CoroutineStart.UNDISPATCHED) {
            try {
                JailbreakRun(c) {}.run()
            } catch (e: CancellationException) {
                cancelled = true
                throw e
            }
        }
        asked.await()
        job.cancel()
        job.join()
        assertTrue(cancelled)
        assertEquals(listOf(1, 0), listOf(c.closes, c.restCalls))
    }
}
