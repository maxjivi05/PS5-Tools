package dev.ps5tools.remote.play

import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Test

class PlaySlotTest {
    private val log = mutableListOf<String>()

    @Test
    fun aNewOwnerWaitsForTheOpenAndShutsTheOldOneFirst() = runBlocking {
        val slot = PlaySlot()
        val opened = CompletableDeferred<Unit>()
        val old = launch(start = CoroutineStart.UNDISPATCHED) {
            slot.take("old", { log += "shut old" }) {
                opened.await()
                log += "open old"
            }
        }
        val new = launch(start = CoroutineStart.UNDISPATCHED) { slot.take("new", { log += "shut new" }) { log += "open new" } }
        assertEquals(emptyList<String>(), log)
        opened.complete(Unit)
        old.join()
        new.join()
        assertEquals(listOf("open old", "shut old", "open new"), log)
    }

    @Test
    fun aLateLeaveDoesNotTouchTheNewOwner() = runBlocking {
        val slot = PlaySlot()
        slot.take("old", { log += "shut old" }) {}
        slot.take("new", { log += "shut new" }) {}
        slot.leave("old")
        slot.hold("old") { log += "old again" }
        slot.hold("new") { log += "new runs" }
        slot.leave("new")
        slot.leave("new")
        assertEquals(listOf("shut old", "new runs", "shut new"), log)
    }

    @Test
    fun theSameOwnerKeepsTheSlot() = runBlocking {
        val slot = PlaySlot()
        repeat(2) { slot.take("one", { log += "shut" }) { log += "open" } }
        assertEquals(listOf("open", "open"), log)
    }
}
