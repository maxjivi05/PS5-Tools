package dev.ps5tools.remote.ui

import dev.ps5tools.remote.data.ConsoleStore
import dev.ps5tools.remote.data.LocalLink
import dev.ps5tools.remote.data.SavedConsole
import java.util.concurrent.atomic.AtomicInteger
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.Assert.assertEquals
import org.junit.Test

class ConsoleHomeTest {
    private object Empty : ConsoleStore {
        override val consoles = flowOf(emptyList<SavedConsole>())
        override val onboarded = flowOf(true)
        override suspend fun setOnboarded() {}
        override suspend fun updateConsoles(change: (List<SavedConsole>) -> List<SavedConsole>) {}
    }

    private val scope = CoroutineScope(Job() + Dispatchers.Default)
    private val changes = MutableSharedFlow<Unit>(extraBufferCapacity = 1)
    private val asked = AtomicInteger()
    @Volatile private var link: LocalLink? = null
    private val home = ConsoleHome(scope, Empty, { asked.incrementAndGet(); link }, changes, { _, _, _, _, _ -> error("unused") }) { null }

    private suspend fun offline() = home.scan.first { it.noWifi }
    private suspend fun online() = home.scan.first { it.scanning || it.scanned && !it.noWifi }

    @Test
    fun wifiThatComesBackOnScreenStartsAScan() = check {
        val shown = scope.launch { home.follow() }
        offline()
        changes.subscriptionCount.first { it == 1 }
        link = LocalLink("127.0.0.1", 30)
        changes.emit(Unit)
        online()
        shown.cancel()
    }

    @Test
    fun wifiThatCameBackWhileAwayIsSeenOnReturn() = check {
        val first = scope.launch { home.follow() }
        offline()
        first.cancel()
        link = LocalLink("127.0.0.1", 30)
        scope.launch { home.follow() }
        online()
        assertEquals(2, asked.get())
    }

    private fun check(block: suspend () -> Unit) = runBlocking {
        try {
            withTimeout(10_000) { block() }
        } finally {
            scope.cancel()
        }
    }
}
